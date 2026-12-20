// SPDX-License-Identifier: GPL-3.0-only
// Play as a unit: CeTankCamera, CeLookCamera, chase/1P view smoothing, HUD telemetry/overlay,
// and camera/mouse/visibility hooks. Split from ce_playunit.cpp.
#ifdef CE_VERSION

#include "ce_playunit_internal.h"

namespace ce_playunit
{

FMatrix LookOrientation()
{
	float r[3], f[3], d[3];
	CePlayUnitLookAxes(gLookYaw, gLookPitch, r, f, d);
	// the engine's matrices are built from rows: the camera's axes are the columns
	return FMatrix(FVector(r[0], f[0], d[0]), FVector(r[1], f[1], d[1]), FVector(r[2], f[2], d[2]));
}

// Model-relative view positions are private to the currently possessed unit.
// The camera rotates directly; only the near/far view rail is eased.
CePlayUnitCameraRig gUnitViewRig = {};
CePlayUnitCameraState gUnitViewState = {};
bool gUnitViewMade = false, gUnitViewHideBody = false;
bool gUnitViewModeChanged = false;
float gUnitViewAimStart = 0.f;
CePlayUnitCameraPose gUnitViewLastPose = {};
int gUnitViewThird = kCePlayUnitCameraWide;
unsigned long long gUnitViewFrame = 0, gUnitViewNs = 0;
unsigned long long ViewNs();

void ResetUnitView() {
    gUnitViewRig = CePlayUnitCameraRig();
    CePlayUnitCameraReset(&gUnitViewState, 0, kCePlayUnitCameraWide);
    gUnitViewMade = gUnitViewHideBody = false;
    gUnitViewModeChanged = false;
    gUnitViewAimStart = 0.f;
    gUnitViewLastPose = CePlayUnitCameraPose();
    gUnitViewThird = kCePlayUnitCameraWide;
    gUnitViewFrame = gUnitViewNs = 0;
}

bool MakeUnitView(CUnit *unit) {
    if (!gDriving || gViewMode != kViewLook || !unit) return false;
    const size_t identity = reinterpret_cast<size_t>(unit);
    if (gUnitViewMade && gUnitViewState.identity == identity) return gUnitViewRig.valid;
    const CBoundingBox *box = unit->GetBoundingBox();
    if (!box || !box->mValid) return false;
    const float scale = unit->GetRenderScale();
    if (!(scale > 0.0f)) return false;
    const float origin[3] = {box->mOrigin.X, box->mOrigin.Y, box->mOrigin.Z};
    const float axes[3] = {box->mAxes.X, box->mAxes.Y, box->mAxes.Z};
    float lo[3], hi[3], eye[3];
    for (int i = 0; i != 3; ++i) {
        lo[i] = (origin[i] - axes[i]) * scale;
        hi[i] = (origin[i] + axes[i]) * scale;
    }
    const bool haveEye = gOnFoot ? CePlayUnitCameraFootEye(lo, hi, eye) : CePlayUnitCameraVehicleEye(lo, hi, eye);
    const CePlayUnitCameraLaw &camLaw = gOnFoot ? CePlayUnitCameraFootLaw()
#ifdef CE_VERSION
        : (gIsCarrier ? CePlayUnitCameraCarrierLaw()
            : (gIsBomber ? CePlayUnitCameraBomberLaw()
                : (gDrivenClass == CE_PLAYUNIT_CLASS_AIRCRAFT ? CePlayUnitCameraAircraftLaw() : CePlayUnitCameraVehicleLaw())));
#else
        : CePlayUnitCameraVehicleLaw();
#endif
    if (!CePlayUnitCameraBuild(&gUnitViewRig, lo, hi, camLaw, haveEye ? eye : NULL)) return false;
    // every unit starts in the wide view: a soldier whole in the picture, over his right shoulder, the reticle clear beside him (Close cuts him at the knees)
    CePlayUnitCameraReset(&gUnitViewState, identity, kCePlayUnitCameraWide);
    gUnitViewMade = true;
    gUnitViewHideBody = false;
    gUnitViewAimStart = 0.f;
    gUnitViewLastPose = CePlayUnitCameraPose();
    gUnitViewThird = kCePlayUnitCameraWide;
    gUnitViewFrame = gUnitViewNs = 0;
    return true;
}


bool QueryUnitViewLimits(CUnit *unit, const float *at, const CePlayUnitCameraPose &wanted, CePlayUnitCameraLimits *limits)
{
#ifdef CE_VERSION
	if (!unit || !at || !limits || !MAP.mGeometryLoaded || WORLD.mWorldLevel < 0 ||
	    MAP.mGridWidth <= 1 || MAP.mGridHeight <= 1)
		return false;
	limits->arm = -1.f;
	limits->headroom = -1.f;
	bool any = false;
	const ULONG ignoreTypes = THING_TYPE_AMMUNITION | THING_TYPE_EXPLOSION |
	                          THING_TYPE_TREE | THING_TYPE_INFANTRY | THING_TYPE_ANIMAL;
	// 1. Overhead ceiling / bridge / roof check above the unit's root toward the camera anchor,
	//    skipping attached child/parent components so multi-part hulls never collapse their own headroom.
	if (wanted.anchor[2] < at[2] - 0.25f)
	{
		const FVector headStart(at[0], at[1], at[2] - 0.25f);
		const FVector headEnd(wanted.anchor[0], wanted.anchor[1], wanted.anchor[2] - 0.45f);
		const float headLen = (headEnd - headStart).Magnitude();
		if (headLen > 1e-3f)
		{
			const FVector headDir = (headEnd - headStart) * (1.f / headLen);
			float headOff = 0.f;
			for (int hop = 0; hop < 8 && headOff < headLen; ++hop)
			{
				CWorldLineColReport headHit;
				if (WORLD.FindFirstThingToHitLine(CLine(headStart + headDir * headOff, headEnd), unit, &headHit,
				        FALSE, TRUE, 2, ignoreTypes, FALSE) != kCollideNothing &&
				    isfinite(headHit.mDistToImpact) && headHit.mDistToImpact >= 0.f)
				{
					if (headHit.mHitThing && IsOwnOrAttached(unit, headHit.mHitThing))
					{
						headOff += headHit.mDistToImpact + 0.35f;
						continue;
					}
					const float d = headOff + headHit.mDistToImpact;
					if (d < headLen)
					{
						float freeHead = (0.25f + d) - 0.45f;
						if (freeHead < 0.f) freeHead = 0.f;
						limits->headroom = freeHead;
						any = true;
					}
				}
				break;
			}
		}
	}
	// 2. Third-person arm line-of-sight & terrain slope clearance from anchor toward eye,
	//    skipping attached child/parent components of multi-part units.
	if (!wanted.firstPerson && wanted.arm > 1e-3f)
	{
		float anchorZ = wanted.anchor[2];
		if (limits->headroom >= 0.f && at[2] - anchorZ > limits->headroom)
			anchorZ = at[2] - limits->headroom;
		const FVector anchor(wanted.anchor[0], wanted.anchor[1], anchorZ);
		const FVector armVec(wanted.eye[0] - wanted.anchor[0],
		                     wanted.eye[1] - wanted.anchor[1],
		                     wanted.eye[2] - wanted.anchor[2]);
		const float armLen = armVec.Magnitude();
		if (armLen > 1e-3f)
		{
			const FVector armDir = armVec * (1.f / armLen);
			const float wallPad = 0.45f;
			float maxArm = armLen;
			float armOff = 0.f;
			const float totalArm = armLen + wallPad;
			for (int hop = 0; hop < 8 && armOff < totalArm; ++hop)
			{
				CWorldLineColReport armHit;
				if (WORLD.FindFirstThingToHitLine(CLine(anchor + armDir * armOff, anchor + armDir * totalArm), unit, &armHit,
				        FALSE, TRUE, 2, ignoreTypes, FALSE) != kCollideNothing &&
				    isfinite(armHit.mDistToImpact) && armHit.mDistToImpact >= 0.f)
				{
					if (armHit.mHitThing && IsOwnOrAttached(unit, armHit.mHitThing))
					{
						armOff += armHit.mDistToImpact + 0.35f;
						continue;
					}
					float safeArm = (armOff + armHit.mDistToImpact) - wallPad;
					if (safeArm < 0.f) safeArm = 0.f;
					if (safeArm < maxArm)
					{
						maxArm = safeArm;
						limits->arm = maxArm;
						any = true;
					}
				}
				break;
			}
			const float minClear = gOnFoot ? (gUnitViewRig.span * 0.10f) : kLookClearance;
			FVector aGround = anchor;
			const float anchorFloor = MAP.Collide(aGround);
			if (isfinite(anchorFloor) && anchor.Z <= anchorFloor - 0.05f && maxArm > 1e-3f)
			{
				const int kSteps = 12;
				float prevS = 0.f;
				for (int i = 1; i <= kSteps; ++i)
				{
					const float s = maxArm * (float(i) / float(kSteps));
					FVector sample = anchor + armDir * s;
					const float gZ = MAP.Collide(sample);
					if (isfinite(gZ) && sample.Z > gZ - minClear)
					{
						float loS = prevS, hiS = s;
						for (int b = 0; b < 6; ++b)
						{
							const float midS = 0.5f * (loS + hiS);
							FVector midPt = anchor + armDir * midS;
							const float midG = MAP.Collide(midPt);
							if (isfinite(midG) && midPt.Z > midG - minClear)
								hiS = midS;
							else
								loS = midS;
						}
						limits->arm = loS;
						any = true;
						break;
					}
					prevS = s;
				}
			}
		}
	}
	return any;
#else
	(void)unit;
	(void)at;
	(void)wanted;
	(void)limits;
	return false;
#endif
}

FVector ClampUnitViewGround(FVector eye) {
    FVector ground = eye;
	const float groundZ = MAP.Collide(ground);
	const float waterZ = MAP.GetWaterLevel();
	const bool submerged = gIsSubmarine && gUnit && gUnit->GetPos().Z > waterZ + 1.f;
	const float surfZ = (!submerged && isfinite(waterZ) && waterZ < groundZ) ? waterZ : groundZ;
	const float floor = surfZ - (gOnFoot ? (gUnitViewRig.span * 0.10f) : kLookClearance);
	if (eye.Z > floor) eye.Z = floor;
	return eye;
}

bool UnitViewPose(const FVector &place, CePlayUnitCameraPose &pose) {
    CUnit *unit = Held();
    if (!MakeUnitView(unit)) return false;
    const unsigned long long frame = PortPresentCount();
    if (frame != gUnitViewFrame || !gUnitViewNs) {
        const unsigned long long now = ViewNs();
        const float dt = gUnitViewNs && now >= gUnitViewNs
            ? float(double(now - gUnitViewNs) * 1.0e-9) : 0.0f;
        CePlayUnitCameraAdvance(&gUnitViewState, gUnitViewRig,
            reinterpret_cast<size_t>(unit), GAME.IsPaused() ? 0.0f : dt);
        gUnitViewFrame = frame;
        gUnitViewNs = now;
    }
    const float at[3] = {place.X, place.Y, place.Z};
    if (!CePlayUnitCameraPoseFor(gUnitViewState, gUnitViewRig, at,
            gLookYaw, gLookPitch, NULL, NULL, &pose)) return false;
    CePlayUnitCameraLimits limits;
    if (QueryUnitViewLimits(unit, at, pose, &limits)) {
        if (!CePlayUnitCameraPoseFor(gUnitViewState, gUnitViewRig, at,
                gLookYaw, gLookPitch, NULL, &limits, &pose)) return false;
    }
    const FVector eye = ClampUnitViewGround(FVector(pose.eye[0], pose.eye[1], pose.eye[2]));
    pose.eye[0] = eye.X; pose.eye[1] = eye.Y; pose.eye[2] = eye.Z;
    gUnitViewAimStart = pose.aimStart;
    gUnitViewLastPose = pose;
#ifdef CE_VERSION
    gUnitViewHideBody = (gSpotter.enabled && gSpotter.mode != CE_SPOTTER_OFF) ? false : pose.hideBody;
#else
    gUnitViewHideBody = pose.hideBody;
#endif
    return true;
}

bool UnitViewHidesBody() {
#ifdef CE_VERSION
    if (gSpotter.enabled && gSpotter.mode != CE_SPOTTER_OFF) return false;
#endif
    return gUnitViewMade && gUnitViewRig.valid ? gUnitViewHideBody : gFootFirstPerson;
}

float *CeUnitLookExtraPitch();

CePlayUnitLookLaw UnitLookLaw() {
    CePlayUnitLookLaw law = gOnFoot ? CePlayUnitFootLook() : CePlayUnitTankLook();
    if (gOnFoot) { law.pitchUp = -1.30f; law.pitchDown = 1.30f; }
    float *extra = CeUnitLookExtraPitch();
    if (extra[0] < law.pitchUp) law.pitchUp = extra[0];
    if (extra[1] > law.pitchDown) law.pitchDown = extra[1];
    return law;
}
float *CeUnitLookExtraPitch() { static float extra[2] = {0.f, 0.f}; return extra; }

const char *UnitViewName(int view) {
    if (view == kCePlayUnitCameraFirst) return "First person";
    if (gOnFoot) return view == kCePlayUnitCameraClose ? "Close shoulder" : "Wide shoulder";
    return view == kCePlayUnitCameraClose ? "Close view" : "Wide view";
}

FVector FootAimEye(const FVector &place)
{
    const float at[3] = {place.X, place.Y, place.Z};
    float point[3];
    CePlayUnitFootFirstEye(at, point);
    FVector eye(point[0], point[1], point[2]), ground(eye);
    const float floor = MAP.Collide(ground) - 0.25f;
    if (eye.Z > floor) eye.Z = floor;
    return eye;
}

FVector LookEye(const FVector &place)
{
    CePlayUnitCameraPose pose;
    if (UnitViewPose(place, pose)) return FVector(pose.eye[0], pose.eye[1], pose.eye[2]);
	const float at[3] = {place.X, place.Y, place.Z};
	float eye[3];
	if (gOnFoot && gFootFirstPerson) return FootAimEye(place);
	CePlayUnitLookEye(at, gLookYaw, gLookPitch, (gOnFoot ? CePlayUnitFootLook() : CePlayUnitTankLook()), eye);
	if (gOnFoot) { eye[0] += 0.42f*cosf(gLookYaw); eye[1] += 0.42f*sinf(gLookYaw); }
	FVector p(eye[0], eye[1], eye[2]);
	FVector ground = p;
	const float floor = MAP.Collide(ground) - (gOnFoot ? 0.3f : kLookClearance);
	if (p.Z > floor) p.Z = floor;
	return p;
}

FVector AdjustedFirstPersonEye(const FVector &eye)
{
	if (!gDriving || gOnFoot || !UnitViewHidesBody() || !gUnitViewMade || !gUnitViewRig.valid) return eye;
	const float firstFrac = gUnitViewState.rail > 1.f ? (gUnitViewState.rail >= 2.f ? 1.f : (gUnitViewState.rail - 1.f)) : 0.f;
	if (!(firstFrac > 0.f)) return eye;
	float adj[3] = {0.f, 0.f, 0.f};
	CePlayUnitFirstPersonEyeAdjust(gDrivenClass, gUnitViewRig.span, adj);
	const float cy = cosf(gLookYaw), sy = sinf(gLookYaw);
	FVector out = eye;
	out.X += (cy * adj[0] - sy * adj[1]) * firstFrac;
	out.Y += (sy * adj[0] + cy * adj[1]) * firstFrac;
	out.Z += adj[2] * firstFrac;
	FVector g = out;
	const float floorZ = MAP.Collide(g) - 0.35f;
	if (out.Z > floorZ) out.Z = floorZ;
	return out;
}

// The driven unit's camera: the player's look while the view is the look (the default), the game's own third-person camera on the unit otherwise. The game's interpolation
// between updates moves only the unit's place (GetOldPos), never the look, which is the player's at every frame.
class CeLookCamera : public CeTankCamera
{
public:
	explicit CeLookCamera(CUnit *unit) : CeTankCamera(unit) {}
	virtual FVector GetPos() { CThing *t = GetThing(); return t && gViewMode == kViewLook ? AdjustedFirstPersonEye(LookEye(t->GetPos())) : CeTankCamera::GetPos(); }
	virtual FMatrix GetOrientation() { return gViewMode == kViewLook ? LookOrientation() : CeTankCamera::GetOrientation(); }
	virtual FVector GetOldPos() { CThing *t = GetThing(); return t && gViewMode == kViewLook ? AdjustedFirstPersonEye(LookEye(t->GetOldPos())) : CeTankCamera::GetOldPos(); }
	virtual FMatrix GetOldOrientation() { return gViewMode == kViewLook ? LookOrientation() : CeTankCamera::GetOldOrientation(); }
};

void LookShown(CUnit *unit, CGenericCamera *view)
{
	if (gSpotter.enabled && gSpotter.mode != CE_SPOTTER_OFF)
	{
		const FVector upos = unit->GetRenderPos();
		const float uArr[3] = {upos.X, upos.Y, upos.Z};
		const float focusX = gSpotter.hasShell ? gSpotter.shellPos[0] : (gSpotter.hasImpact ? gSpotter.impactPos[0] : upos.X);
		const float focusY = gSpotter.hasShell ? gSpotter.shellPos[1] : (gSpotter.hasImpact ? gSpotter.impactPos[1] : upos.Y);
		const float waterZ = MAP.GetWaterLevel();
		auto surfaceAt = [](void *ctx, float x, float y) -> float
		{
			const float wz = *static_cast<const float *>(ctx);
			return CePlayUnitSurfaceAt(TerrainHeight, NULL, x, y, wz);
		};
		const float terrainZ = CePlayUnitSurfaceAt(TerrainHeight, NULL, focusX, focusY, waterZ);
		float e[3], r[3], f[3], d[3];
		if (CePlayUnitSpotterCameraPose(gSpotter, uArr, gLookYaw, terrainZ, e, r, f, d, surfaceAt, const_cast<float *>(&waterZ)))
		{
			gUnitViewHideBody = false;
			view->mPos = FVector(e[0], e[1], e[2]);
			view->mOrientation = FMatrix(FVector(r[0], f[0], d[0]), FVector(r[1], f[1], d[1]), FVector(r[2], f[2], d[2]));
			view->mZoom = 1.f;
			return;
		}
	}
	view->mPos = AdjustedFirstPersonEye(LookEye(unit->GetRenderPos()));
	view->mOrientation = LookOrientation();
	view->mZoom = 1.f;
}


void PutCameraOn(CUnit *u)
{
	const FVector heading = u->GetOrientation().GetColumnY();
	gLookYaw = CePlayUnitLookYawOf(heading.X, heading.Y);
	gLookPitch = gOnFoot ? 0.08f : kLookStartPitch;
	gMouseQuiet = ~0u;
	gCamera = new (MEMTYPE_CAMERA) CeLookCamera(u);
	GAME.SetCurrentCamera(0, gCamera, TRUE);
}

// A cutscene or remote camera can borrow our still-live camera and restore it later. Wait for that hand-back rather than deleting a pointer the borrower still retains.
void ReconcileCamera()
{
	if (gDriving || !gCamera || GAME.IsFreeCameraOn(0) || GAME.GetCamera(0) != gCamera) return;
	CPlayer *player = GAME.GetPlayer(0);
	if (player && player->GetBattleEngine())
	{
		player->GotoControlView();
		TestOnCameraRestored();
	}
}

// Resolve a remembered squad only through this level's live registry. Pointer equality alone
// is not identity, and a former last-member squad may already have been retired.

// ---- the displayed camera ---------------------------------------------------------------------------------------------------------------

// The clock the settling reads, in nanoseconds as an integer, so that the time between two frames is exact whatever the machine's uptime (the game's x87 unit is left at single
// precision, which cannot hold the difference of two readings of a clock in milliseconds after a day or two; PARITY.md, "Frame feel"). A virtual clock gives the frames' own 1/30 s.
unsigned long long ViewNs()
{
	if (PortClockVirtual()) return (unsigned long long)PortPresentCount() * 33333333ull;
	return PortClockRawNs();
}

void ViewReset()
{
    ResetUnitView();
	memset(&gSmoother, 0, sizeof(gSmoother));
	gShownFrame = ~0u;
	gShownMade = false;
}

// The displayed camera for this frame: the rigid one (pos, ori), hung from the unit's displayed position with its tilt and offset settled (ce_playunit_view.h). The settling moves
// once for each frame, by the time since the last one; a frame's other views are shown the camera the first one was.
void SmoothView(CUnit *unit, FVector *pos, FMatrix *ori)
{
	const unsigned frame = PortPresentCount();
	if (frame == gShownFrame)
	{
		if (gShownMade) { *pos = gShownPos; *ori = gShownOri; }
		return;
	}
	gShownFrame = frame;
	gShownMade = false;
	const unsigned long long now = ViewNs();
	const float dt = gSmoother.valid && now > gShownNs ? (float)((double)(now - gShownNs) * 1e-9) : 0.f;
	gShownNs = now;
	const FVector anchor = unit->GetRenderPos();
	const FVector heading = unit->GetRenderOrientation().GetColumnY();
	const float unitYaw = atan2f(heading.Y, heading.X);
	const FVector right = ori->GetColumnX(), forward = ori->GetColumnY(), offset = *pos - anchor;
	const float r[3] = {right.X, right.Y, right.Z}, f[3] = {forward.X, forward.Y, forward.Z}, o[3] = {offset.X, offset.Y, offset.Z};
	CeUnitView target, shown;
	if (!CeUnitViewDescribe(r, f, o, unitYaw, &target))
	{
		gSmoother.valid = false;
		return;
	}
	CeUnitViewStep(&gSmoother, target, dt, kUnitViewOmega, &shown);
	float sr[3], sf[3], so[3];
	CeUnitViewBuild(shown, unitYaw, sr, sf, so);
	const float su[3] = {sr[1] * sf[2] - sr[2] * sf[1], sr[2] * sf[0] - sr[0] * sf[2], sr[0] * sf[1] - sr[1] * sf[0]};
	// the engine's matrices are built from rows: the camera's axes are the columns
	gShownOri = FMatrix(FVector(sr[0], sf[0], su[0]), FVector(sr[1], sf[1], su[1]), FVector(sr[2], sf[2], su[2]));
	gShownPos = anchor + FVector(so[0], so[1], so[2]);
	gShownMade = true;
	*pos = gShownPos;
	*ori = gShownOri;
}

}  // namespace ce_playunit

using namespace ce_playunit;

// ---- the hooks ----------------------------------------------------------------------------------------------------------------------


// Rendering may follow an actor's displayed transform without changing the
// logical camera queried by gameplay. The returned camera is never installed
// in GAME and carries no unit pointer or lease across frames. The displayed
// camera is the game's camera carried to the unit's displayed pose; unless
// BEA_PORT_TANK_VIEW says otherwise its tilt and offset are then settled
// (ce_playunit_view.h), which spreads what uneven ground does to the game's
// camera in each update over the frames of about a fifth of a second.
// The soldier remains a normal world object. Only its own image is omitted
// when it is the live first-person camera's owner.
// The engine draws a viewpoint through its own copy of the camera it was given (CEngine::SetViewpoint makes a CInterpolatedCamera of it), never the one this
// module hands the hook, so the first-person view is recognised by where the drawing camera stands: exactly at the view's eye. (Compared by identity, the hide
// never held in the game: the body was out of sight only because the eye is inside the head, and the raised rifle showed when the soldier stood to fire.)
bool DrawnFromFootEye()
{
	CCamera *drawing = ENGINE.GetCamera();
	if (!drawing || !gFootRenderedView) return false;
	const FVector a = drawing->GetPos(), b = const_cast<CCamera *>(gFootRenderedView)->GetPos();
	return fabsf(a.X - b.X) < 1e-4f && fabsf(a.Y - b.Y) < 1e-4f && fabsf(a.Z - b.Z) < 1e-4f;
}

bool PortCePlayUnitHidesOwnMesh(const CThing *thing)
{
    TestNoteHideOwnMesh(thing);
    return !gMirrorPass && gDriving && UnitViewHidesBody() && thing && thing == gUnit &&
        gCamera && gFootRenderedView && DrawnFromFootEye() &&
	    GAME.GetCamera(0) == gCamera && GAME.GetCurrentLevel() == gLevel && !GAME.IsFreeCameraOn(0);
}


CCamera *PortCePlayUnitRenderCamera(CCamera *original, CPlayer *player) {
    if (!gDriving || !gCamera || original != gCamera ||
        GAME.GetCurrentCamera(0) != gCamera || player != GAME.GetPlayer(0) ||
        GAME.GetCurrentLevel() != gLevel || !Allowed(true)) return original;
    CUnit *unit = Held();
    if (!unit || unit != gUnit || unit->IsDying() || gViewMode == kViewStock) return original;
    static CGenericCamera view;
    if (gViewMode == kViewLook)
    {
        LookShown(unit, &view);
        gFootRenderedView = UnitViewHidesBody() ? &view : NULL;
        return &view;
    }
    const FVector rawPos = unit->GetPos();
    const FMatrix correction = unit->GetRenderOrientation() * unit->GetOrientation().Transpose();
    FVector pos = unit->GetRenderPos() + correction * (original->GetPos() - rawPos);
    FMatrix ori = correction * original->GetOrientation();
    if (gViewMode == kViewSmooth) SmoothView(unit, &pos, &ori);
    view.mPos = pos;
    view.mOrientation = ori;
    view.mZoom = original->GetZoom();
    return &view;
}

// Read-only state for a test kit (ce_playunit.h): no behaviour of their own.
bool CePlayUnitDrivingNow()
{
	return gDriving && Held() != NULL;
}

const char *CePlayUnitDrivenClass()
{
	CUnit *u = gDriving ? Held() : NULL;
	if (!u || !u->GetUnitData() || !u->GetUnitData()->mName) return "";
	return u->GetUnitData()->mName;
}

bool CePlayUnitDrivenPose(float pos[3], float *headingDeg, float *speedUps)
{
	CUnit *u = gDriving ? Held() : NULL;
	if (!u) return false;
	const FVector p = u->GetPos(), v = u->GetVelocity();
	if (pos) { pos[0] = p.X; pos[1] = p.Y; pos[2] = p.Z; }
	if (headingDeg) *headingDeg = u->GetCurrentOrientation().mYaw * (180.f / 3.14159265f);
	if (speedUps) *speedUps = sqrtf(v.X * v.X + v.Y * v.Y) * 20.f;
	return true;
}

bool CePlayUnitAimNow(float point[3], int *fireState)
{
	if (fireState) *fireState = gFireState - CE_PLAYUNIT_FIRE_READY;	// the rules' order: none, ready, arming, recovering, out of range, blocked
	if (point) { point[0] = gAimPoint.X; point[1] = gAimPoint.Y; point[2] = gAimPoint.Z; }
	return gDriving && gAimValid;
}


extern float HUD_SAFE_AREA;	// Hud.cpp: the HUD's safe area, as a share of the window
// The HUD's focus and overlay while a unit is driven with the look (ce_playunit.h, patch 0285).
bool CePlayUnitHudFocusOf(CePlayUnitHudFocus *out)
{
	if (!out || !gDriving || !gCamera || gViewMode != kViewLook || GAME.GetCurrentCamera(0) != gCamera || GAME.GetCurrentLevel() != gLevel || !Allowed(true))
		return false;
	CUnit *u = Held();
	if (!u || u != gUnit || u->IsDying() || !(u->GetMaxLife() > 0.0001f)) return false;
	const FVector p = u->GetRenderPos();
	out->x = p.X; out->y = p.Y; out->z = p.Z;
	out->yaw = gLookYaw;
	out->life = u->GetLife() > 0.f ? u->GetLife() : 0.f;
	out->fullLife = u->GetMaxLife();
	out->allegiance = (int)u->GetAllegiance();
	return true;
}

bool CePlayUnitHudTelemetryOf(CePlayUnitHudTelemetry *out)
{
	if (!out) return false;
	memset(out, 0, sizeof(*out));
	if (!gDriving || !gCamera || GAME.GetCurrentCamera(0) != gCamera || GAME.GetCurrentLevel() != gLevel || !Allowed(true))
		return false;
	CUnit *u = Held();
	if (!u || u != gUnit || u->IsDying() || !(u->GetMaxLife() > 0.0001f)) return false;

	// Cache per rendered frame: CePlayUnitHudRender queries telemetry from ClassPanel, Reticle, and caption helpers.
	const unsigned frame = PortPresentCount();
	if (gHudTelValid && gHudTelFrame == frame)
	{
		*out = gHudTelCache;
		return true;
	}

	out->valid = true;
	out->classId = gDrivenClass >= 0 ? gDrivenClass : CE_PLAYUNIT_CLASS_TANK;
	out->allegiance = (int)u->GetAllegiance();
	out->firstPerson = UnitViewHidesBody();
	out->isDropship = gIsDropship;
	out->isBomber = gIsBomber;
	out->isCarrier = gIsCarrier;
	out->isSubmarine = gIsSubmarine;
	const char *uname = DisplayUnitName(u, "Unit");
	CePlayUnitSanitizeHudText(uname, out->unitName, sizeof(out->unitName));
	CUnit *wpnOwner = u;
	CWeapon *w = gOnFoot ? SelectInfantryWeapon(u, false) : (u->mCurrentWeapon ? u->mCurrentWeapon : FireWeapon(u, false));
	if (!w) w = u->mCurrentWeapon ? u->mCurrentWeapon : FireWeapon(u, false);
	if (!w && u->mChildren.First())
		w = PickBestChildWeapon(u, &wpnOwner);
	const char *wname = (w && w->mData && w->mData->mName) ? w->mData->mName : "PRIMARY";
	CePlayUnitSanitizeHudText(wname, out->weaponName, sizeof(out->weaponName));
	if (gOnFoot)
	{
		out->weaponSlot = gInfantryWeaponSlot.usableRank;
		out->weaponCount = gInfantryWeaponSlot.usableCount;
	}

	const float maxLife = u->GetMaxLife();
	float ratio = maxLife > 0.f ? (u->GetLife() / maxLife) : 0.f;
	if (!(ratio > 0.f)) ratio = 0.f;
	if (ratio > 1.f) ratio = 1.f;
	out->hullPct = int(ratio * 100.f + 0.5f);
	out->headingDeg = int(CePlayUnitHeadingDegFromYaw(u->GetCurrentOrientation().mYaw) + 0.5f) % 360;
	const FVector vel = u->GetVelocity();
	out->speedUps = sqrtf(vel.X * vel.X + vel.Y * vel.Y + vel.Z * vel.Z) * 20.f;
	const FVector pos = u->GetPos();
	const float groundZ = MAP.Collide(pos);
	const float waterZ = MAP.GetWaterLevel();
	const float surfZ = groundZ < waterZ ? groundZ : waterZ;
	out->altitude = surfZ - pos.Z;
	if (out->altitude < 0.f) out->altitude = 0.f;
	out->subDepthMeters = gIsSubmarine && isfinite(waterZ) && pos.Z > waterZ ? (pos.Z - waterZ) : 0.f;
	out->pitchDeg = -(gDrivenClass == CE_PLAYUNIT_CLASS_AIRCRAFT ? gFlightState.pitch : gLookPitch) * (180.f / 3.14159265f);
	out->azDeg = CePlayUnitHeadingDegFromYaw(CePlayUnitWrap(u->Unknown92() + u->mUnknownE0));
	out->elDeg = gBallisticArc.valid ? gBallisticArc.elevationDeg : (-gLookPitch * (180.f / 3.14159265f));
	out->rangeMeters = gBallisticArc.valid ? gBallisticArc.rangeMeters : 0.f;
#ifdef CE_PLAYUNIT_HUD_HAS_MAX_RANGE
	out->maxRangeMeters = (w && w->mMode) ? w->GetMaxRange(gAimValid ? gAimPoint : u->GetPos()) : 0.f;
	out->tooNear = gAimTooNear;
	out->minRangeMeters = gAimMinRange;
#endif
	out->arcOn = gBallisticArc.valid;
	out->spotterMode = gSpotter.mode;
	out->deployState = (int)u->mDeployState;
	out->cargoCount = TransportCargoCount(u);
	out->unloadStatus = EvaluateUnloadFor(u);
	out->fireState = gFireState;
	out->stance = gApplied.fire ? 2 : (out->speedUps > 0.35f ? 1 : 0);

	// World-space barrel-true aim pipper: cast along the weapon's real rendered barrel/nose orientation
	// and project into viewport pixels (cached once per frame; hidden when behind camera, on gravity bombs, or vertical-VLS submarines).
	gLastBarrelValid = false;
	const bool isGravityBombHud = gIsBomber && w && w->mMode && w->mMode->mRound &&
	                              w->mMode->mRound->mGravity > 0.f && w->GetMaxRange(u->GetPos()) <= 20.f;
	if (!gOnFoot && !gIsSubmarine && !isGravityBombHud && w && w->mMode)
	{
		FVector muzzlePos;
		FMatrix muzzleOri;
		WeaponMuzzle(wpnOwner, w, gLaw ? gLaw->muzzleLift : 1.5f, true, &muzzlePos, &muzzleOri);
		FVector bDir = muzzleOri.GetColumnY();
		if (gAimValid && w->mMode && w->mMode->mRound &&
		    !w->mMode->mRound->IsBallistic() && !(w->mMode->mRound->mGravity > 0.f) && !(w->mMode->mRound->mUnknown28 > 0.f))
		{
			const FVector d = gAimPoint - muzzlePos;
			const float horiz = sqrtf(d.X * d.X + d.Y * d.Y);
			if (isfinite(horiz) && horiz >= 1.f)
			{
				const float baseYaw = bDir.Azimuth();
				const float baseEl = bDir.Elevation();
				const bool hasExplicitDefl = isfinite(w->mMode->mMaxDeflection) && isfinite(w->mMode->mMinDeflection) &&
				                             w->mMode->mMaxDeflection < w->mMode->mMinDeflection;
				float wantEl = d.Elevation();
				float wantYaw = d.Azimuth();
				if (w->mData && w->mData->mAdjustAim)
				{
					if (hasExplicitDefl)
					{
						const float elRef = w->mUnknown98 ? 0.f : baseEl;
						wantEl = CePlayUnitClamp(wantEl, elRef + w->mMode->mMaxDeflection, elRef + w->mMode->mMinDeflection);
					}
				}
				else
				{
					float lo = -0.35f, hi = 0.25f;
					if (hasExplicitDefl)
					{
						if (w->mMode->mMaxDeflection < lo) lo = w->mMode->mMaxDeflection;
						if (w->mMode->mMinDeflection > hi) hi = w->mMode->mMinDeflection;
					}
					const float elRef = w->mUnknown98 ? 0.f : baseEl;
					wantEl = CePlayUnitClamp(wantEl, elRef + lo, elRef + hi);
					const float dyaw = CePlayUnitClamp(CePlayUnitWrap(wantYaw - baseYaw), -0.09f, 0.09f);
					wantYaw = CePlayUnitWrap(baseYaw + dyaw);
				}
				bDir = FMatrix(wantYaw, wantEl, 0.f).GetColumnY();
			}
		}
		const float bLen = sqrtf(bDir.X * bDir.X + bDir.Y * bDir.Y + bDir.Z * bDir.Z);
		if (isfinite(bLen) && bLen > 1e-4f)
		{
			bDir = bDir * (1.f / bLen);
			float projDist = gAimValid ? (gAimPoint - muzzlePos).Magnitude() : 120.f;
			const float maxR = w->GetMaxRange(gAimValid ? gAimPoint : (muzzlePos + bDir * 100.f));
			if (!isfinite(projDist) || projDist < 12.f) projDist = 12.f;
			if (isfinite(maxR) && maxR > 12.f && projDist > maxR) projDist = maxR;

			FVector barrelPt = muzzlePos + bDir * projDist;
			const ULONG ignoreTypes = THING_TYPE_AMMUNITION | THING_TYPE_TREE | THING_TYPE_EXPLOSION;
			float bOff = 0.f;
			bool bHit = false;
			for (int hop = 0; hop < 8 && bOff < projDist; ++hop)
			{
				const FVector s0 = muzzlePos + bDir * bOff;
				const FVector s1 = muzzlePos + bDir * projDist;
				CWorldLineColReport wlcr;
				const ECollisionType col = WORLD.FindFirstThingToHitLine(CLine(s0, s1), wpnOwner, &wlcr, FALSE, TRUE, 2, ignoreTypes, TRUE, -1);
				if (col == kCollideThing && wlcr.mHitThing && isfinite(wlcr.mDistToImpact) && wlcr.mDistToImpact >= 0.f)
				{
					if (IsOwnOrAttached(u, wlcr.mHitThing))
					{
						bOff += wlcr.mDistToImpact + 0.5f;
						continue;
					}
					barrelPt = s0 + bDir * wlcr.mDistToImpact;
					bHit = true;
				}
				break;
			}
			if (!bHit)
			{
				const float mArr[3] = {muzzlePos.X, muzzlePos.Y, muzzlePos.Z};
				const float dArr[3] = {bDir.X, bDir.Y, bDir.Z};
				float gHit[3] = {0.f, 0.f, 0.f};
				if (CePlayUnitViewGround(mArr, dArr, projDist, 2.5f, TerrainHeight, NULL, gHit, waterZ))
					barrelPt = FVector(gHit[0], gHit[1], gHit[2]);
			}
			gLastBarrelWorldPt = barrelPt;
			gLastBarrelValid = true;

			const CViewport *vp = ENGINE.GetViewportForViewpoint(0);
			if (vp && vp->Width && vp->Height)
			{
				const D3DXMATRIX *worldM = (const D3DXMATRIX *)&ENGINE.mWorldMatrices[0];
				const D3DXMATRIX *viewM = (const D3DXMATRIX *)&ENGINE.mViewMatrices[0];
				const D3DXMATRIX *projM = (const D3DXMATRIX *)&ENGINE.mProjectionMatrices[0];
				D3DXVECTOR3 wvPt(barrelPt.X, barrelPt.Y, barrelPt.Z), vPt(0.f, 0.f, 0.f);
				D3DXMATRIX wv;
				D3DXMatrixMultiply(&wv, worldM, viewM);
				D3DXVec3TransformCoord(&vPt, &wvPt, &wv);
				if (isfinite(vPt.z) && vPt.z > 0.5f)
				{
					D3DVIEWPORT9 dvp = {DWORD(vp->X), DWORD(vp->Y), DWORD(vp->Width), DWORD(vp->Height), 0.f, 1.f};
					D3DXVECTOR3 scr(0.f, 0.f, 0.f);
					D3DXVec3Project(&scr, &wvPt, &dvp, projM, viewM, worldM);
					if (isfinite(scr.x) && isfinite(scr.y) && isfinite(scr.z) && scr.z >= 0.f && scr.z <= 1.f)
					{
						out->barrelPipperValid = true;
						out->barrelPipperX = scr.x;
						out->barrelPipperY = scr.y;
						const float cx = float(vp->X) + float(vp->Width) * 0.5f;
						const float cy = float(vp->Y) + float(vp->Height) * 0.5f;
						out->barrelOnTarget = hypotf(scr.x - cx, scr.y - cy) <= 12.f;
					}
				}
			}
		}
	}

	gHudTelFrame = frame;
	gHudTelValid = true;
	gHudTelCache = *out;
	return true;
}

bool CePlayUnitHudOverlay(CPlayer *player, int viewpoint)
{
	CePlayUnitHudFocus focus;
	if (viewpoint != 0 || !player || player != GAME.GetPlayer(0) || GAME.GetCamera(0) != gCamera || !CePlayUnitHudFocusOf(&focus)) return false;
	CBattleEngine *be = player->GetBattleEngine();
	if (!be || be->IsDying()) return false;
	// the viewport and its safe area, as CHud::RenderOverlayForViewpoint sets them for the Battle Engine's view
	ENGINE.SelectViewpoint(viewpoint);
	CViewport *vp = ENGINE.GetViewportForViewpoint(viewpoint);
	if (!vp) return false;
	HUD.mViewportWidth = float(vp->Width);
	HUD.mViewportHeight = float(vp->Height);
	HUD.mViewportX = float(vp->X);
	HUD.mViewportY = float(vp->Y);
	HUD.mSafeWidth = HUD.mViewportWidth;
	HUD.mSafeHeight = HUD.mViewportWidth;
	HUD.mSafeX = HUD.mViewportX;
	HUD.mSafeY = HUD.mViewportY;
	const float sw = float(PLATFORM.GetWindowWidth()), sh = float(PLATFORM.GetWindowHeight());
	const float aw = HUD_SAFE_AREA * sw, ah = HUD_SAFE_AREA * sh, left = (sw - aw) * 0.5f, top = (sh - ah) * 0.5f;
	if (HUD.mSafeX < left) { HUD.mSafeWidth -= left - HUD.mSafeX; HUD.mSafeX = left; }
	if (HUD.mSafeY < top) { HUD.mSafeHeight -= top - HUD.mSafeY; HUD.mSafeY = left; }
	if (HUD.mSafeX + HUD.mSafeWidth > left + aw) HUD.mSafeWidth = left + aw - HUD.mSafeX;
	if (HUD.mSafeY + HUD.mSafeHeight > top + ah) HUD.mSafeHeight = top + ah - HUD.mSafeY;
	HUD.mBattleEngine = be;
	HUD.mViewport = vp;
	HUD.mViewpoint = viewpoint;
	HUD.mViewportBottom = HUD.mViewportY + HUD.mViewportHeight;
	HUD.mViewportRight = HUD.mViewportX + HUD.mViewportWidth;
	HUD.mSafeBottom = HUD.mSafeY + HUD.mSafeHeight;
	HUD.mSafeRight = HUD.mSafeX + HUD.mSafeWidth;
	HUD.SetOverlayRenderStates();
	RENDERINFO.SRS(D3DRS_ALPHATESTENABLE, FALSE);
	// Each part inside the HUD scale scope the Battle Engine's overlay gives it (CHud::RenderOverlayForViewpoint, patches 0089, 0190, 0387).
	const int eligible = (!PortCeIsSplitScreen() || PortCeOneScreenMatch()) && ENGINE.GetNumViewpoints() == 1;
	{
		// Projected world target & objective markers (mScreenMarker diamonds), scaled about each marker's own screen position.
		CeHudScope scope(eligible, HUD.mViewportWidth, HUD.mViewportHeight, 0.f, 0.f);
		HUD.RenderWorldTargets();
	}
	{
		CeHudScope scope(eligible, HUD.mViewportWidth, HUD.mViewportHeight, HUD.mViewportRight - HUD_OFFSET_X, HUD.mViewportY + HUD_OFFSET_Y);
		HUD.Render00483530();				// the objective panel
	}
	// Retail Battle Engine mode keeps its centered 300px compass/armour ring via CHud::RenderOverlayForViewpoint.
	// Driven non-BE units suppress the giant BE compass ring so Play Any Unit's compact per-class reticle owns center aim.
	HUD.SetOverlayRenderStates();
	{
		CeHudScope scope(eligible, HUD.mViewportWidth, HUD.mViewportHeight, HUD.mViewportX + HUD_OFFSET_X, HUD.mViewportBottom - HUD_OFFSET_Y);
		// the radar's panel as CHud::RenderWeaponPanel draws it (its backing, outline and north pointer) without the Battle Engine's weapon charge, turned with the look
		HUD.SetOverlayRenderStates();
		RENDERINFO.SRS(D3DRS_ZFUNC, D3DCMP_ALWAYS);
		RENDERINFO.SRS(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
		RENDERINFO.SRS(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
		RENDERINFO.Apply();
		const CePlayUnitHudPalette pal = CePlayUnitHudPaletteFor(focus.allegiance);
		const float x = HUD.mViewportX + HUD_OFFSET_X + 17.f, y = HUD.mViewportBottom + 16.f - HUD_OFFSET_Y;
		CSPRITERENDERER::DrawSprite(x, y, 0.001f, HUD.mRadioView, (ESpriteAlignment)2, SPT_NONE, 1.f, 0.f, 0x6fffffff, 1.f, 1.f, 0.f, 1.f, 0.f, 1.f);
		if (HUD.IsComponentVisible(HP_RADAR))
		{
			HUD.SetAdditive();
			CSPRITERENDERER::DrawSprite(x, y, 0.001f, HUD.mRadarOutline, (ESpriteAlignment)2, SPT_NONE, 1.f, 0.f, pal.radarOutline, 1.f, 1.f, 0.f, 1.f, 0.f, 1.f);
		}
		HUD.SetAlphaBlend();
		const float sn = sinf(focus.yaw), cs = cosf(focus.yaw);
		RENDERINFO.SRS(D3DRS_ZENABLE, FALSE);
		CSPRITERENDERER::DrawSprite(x + 48.f + sn * 45.f, (y - 128.f + 48.f) - cs * 45.f, 0.001f, HUD.mRadioNorth, SA_CENTRE, SPT_NONE, 1.f, focus.yaw, pal.radarNorth, 1.f, 1.f, 0.f, 1.f, 0.f, 1.f);
		HUD.RenderRadar(96.f);				// the radar, centred on the unit and turned with the look (the focus)
	}
	HUD.SetAlphaBlend();
	ce_hook_draw_hud(player, viewpoint);
	return true;
}

// Each poll of the game's mouse (dinput.cpp, after the movement is known and before the game reads it; weakly, so a program without this module has none): while a unit is
// driven with the look camera, the movement turns the look. The game's own use of the movement is not changed.
// ---- the look's mouse (begin)
extern "C" void PortCePlayUnitMouse(long dx, long dy)
{
	if (!gDriving || !gCamera || gViewMode != kViewLook || GAME.IsPaused() || GAME.GetGameState() != GAME_STATE_PLAYING) return;
	if (LT.GetKeytrap() || GAME.IsFreeCameraOn(0) || PortCeCmdMapOpen()) return;
	if (!dx && !dy) return;
	// Match the Battle Engine's own Invert Y (and Jet Invert Y for aircraft) and mouse sensitivity scale.
	const bool invY = (gDrivenClass == CE_PLAYUNIT_CLASS_AIRCRAFT)
		? (CAREER.GetInvertJetYAxis(0) != FALSE)
		: (CAREER.GetInvertYAxis(0) != FALSE);
	if (!invY) dy = -dy;
	const float sens = (gMouseSensitivity > 0.f ? gMouseSensitivity : 7.0f) / 7.0f;
	CePlayUnitLookTurn(&gLookYaw, &gLookPitch, float(dx) * sens, float(dy) * sens, UnitLookLaw());
	gMouseQuiet = 0;
}
// ---- the look's mouse (end)

// The engine's battle-line pass (patch 0240, DXEngine.cpp; weakly, so a program without this module has none): a unit's view shows no HUD (the Battle Engine's
// cockpit, its rings and its radar are the engine's), but while the player drives a unit the mission radio's capsule with its words and portrait, and the battle line's
// map, are drawn as they are over the Battle Engine's view. The radio then also opens and closes as the messages come, instead of all at once on the return.
extern "C" int PortCePlayUnitShowsBattleline(int viewpoint)
{
	if (viewpoint != 0 || !gDriving || !gCamera || GAME.GetCamera(0) != gCamera || GAME.GetCurrentLevel() != gLevel) return 0;
	CUnit *unit = Held();
	return unit && unit == gUnit && !unit->IsDying() ? 1 : 0;
}

extern "C" int PortCePlayUnitIsDriven(const void *unit)
{
	if (!gDriving || !unit || unit != (const void *)gUnit || GAME.GetCurrentLevel() != gLevel) return 0;
	return 1;
}

extern "C" void *PortCePlayUnitControlled(void)
{
	if (!gDriving || !gUnit || GAME.GetCurrentLevel() != gLevel) return NULL;
	CUnit *unit = Held();
	return (unit && unit == gUnit && !unit->IsDying()) ? (void *)unit : NULL;
}

extern "C" int PortCePlayUnitInvertSides(void)
{
	if (!PortCeLayer() || (!(PortCeRecordFeaturesAllowed && PortCeRecordFeaturesAllowed()) && (PortRecording() || FencedEnv()))) return 0;
	if (Present("BEA_NET_HOST") || Present("BEA_NET_JOIN") || NetworkOrLockstepActive()) return 0;
	const int level = GAME.GetCurrentLevel();
	if (!WORLD.IsMultiplayer() || WORLD.GetType() != CWorld::kVersusMultiplayer || level < 850 || level > 899 || CLIPARAMS.mLevelNo != level) return 0;
	return CE_SettingIs("play_side", "muspell") ? 1 : 0;
}

extern "C" int PortCePlayUnitSkipsMeshPart(const void *thing, const char *partName)
{
	if (!gFirstPersonBarrelPass || !thing || thing != gFirstPersonBarrelThing) return 0;
	if (CePlayUnitFirstPersonShouldSkipPart(true, partName)) return 1;
	++gFirstPersonBarrelDrawn;
	return 0;
}


#endif
