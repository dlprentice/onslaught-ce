#ifndef BEA_SEALED /* ce: 0208 */
#include "../platform/common/model_quality.h" // CE-only frame-stable object detail policy.
#endif /* ce */
// rtmesh.cpp: reconstructed from rtmesh.obj (004dc280..004dd5bf); Stuart's release has no copy. The allocations'
// __LINE__ values are the retail ones; the #line directives place them, because the retail file's layout is unknown.
#include "common.h"
class CRTMesh;class CRenderThing;	// STAND-IN (rtti-order): retail's ??_R4 order implies these type records were created in this order (an unidentified header mention); found by an RTTI-order search
#include "rtmesh.h"
#include "meshrenderer.h"
#include "mesh.h"
#ifndef BEA_SEALED /* ce: 0391 */
#ifdef CE_VERSION
#include "../platform/common/portlog.h"
#endif
#endif /* ce */
#include "meshpose.h"
#include "thing.h"
#include "engine.h"
#include "console.h"
#include "DebugLog.h"
#ifndef BEA_SEALED /* ce: 0154 */
#ifndef CE_NETWORK_OFF
#include "ce_network_lockstep.h"
#endif
#endif /* ce */
#include "ParticleManager.h"
#include "frontend.h"
#include "renderinfo.h"
// CRenderThing's inline members, emitted where the table is: retail folds them with the inline CThing members.
// FUNCTION: 0x0050e890
#ifndef BEA_SEALED /* ce: 0005 */
PORT_EMIT float CRenderThing::GetRTRadius()
#else
inline float CRenderThing::GetRTRadius()
#endif /* ce */
{
	return 0.5f;
}

// FUNCTION: 0x00459990
#ifndef BEA_SEALED /* ce: 0005 */
PORT_EMIT void CRenderThing::CreatePolyBuckets()
#else
inline void CRenderThing::CreatePolyBuckets()
#endif /* ce */
{
}

// FUNCTION: 0x00459990
inline void CRenderThing::Activate()
{
}

// FUNCTION: 0x00459990
inline void CRenderThing::Reset()
{
}

// What the mesh render thing reaches outside its own files; declared here until their headers are reconstructed.

class CDXImposter
{
public:
	void		Render(IRenderableThing *thing, SINT alpha, SINT frame);	// 00543300

	UBYTE		mUnknown00[0x44];
	SINT		mNumFrames;					// +0x44
	BOOL		mAnimated;					// +0x48

	static CDXImposter	*FindOrCreate(CInitRenderThing *init, CMESH *mesh, SINT a, SINT b, SINT frames, SINT mode, SINT c);	// 004888f0 (imposter.cpp takes the mode as a SINT)
};

extern UINT		MESH_SURFACE_DETAIL;			// 00630130 (MeshRenderer.cpp; 100 unless a mesh is being drawn)
// CMeshRenderer::mRenderMode (00704e48: 4 forces imposters) is declared in meshrenderer.h.

// CMeshPart::EvaluatePose owns the seven-argument pose operation at 004b4de0.

// The console variables Init registers once.
bool			FORCE_OBJECT_IMPOSTERS = false;	// 0083cd58: initialised, so laid out in definition order (4-aligned: loaded as a dword and masked)
static bool		sVariablesRegistered = false;	// 0083cd59
float			IMPOSTER_FADE_START = 39.0f;	// 00631e94
float			IMPOSTER_FADE_END = 40.0f;		// 00631e98
float			MESH_LOD_BIAS = 1.0f;			// 00631e88
float			MESH_LOD_MED_THRESHOLD = 10.0f;	// 00631e8c
float			MESH_LOD_LOW_THRESHOLD = 20.0f;	// 00631e90
bool			MESH_LOD_IGNORE_ZOOM = false;		// 0083cd5a
bool			SNOW_LAYER_ENABLE = false;			// 0083cd5b
float			MESH_TEXTURE_LOD_BIAS = 100.0f;	// 00631e9c
float			MESH_SURFACE_LOD_BIAS = 400.0f;	// 00631ea0

CRTMesh		*CRTMesh::sRenderedLastFrame = NULL;
CRTMesh		*CRTMesh::sRenderedThisFrame = NULL;

// FUNCTION: 0x004dc280 init:ZERO_FVECTOR
// FUNCTION: 0x004dc2a0 init:ID_FMATRIX

//******************************************************************************************
#line 53
void CRTMesh::Init(CInitRenderThing *init)	// FUNCTION: 0x004dc370
{
	CRenderThing::Init(init);

	if (!sVariablesRegistered)
	{
		CONSOLE.RegisterVariable("cg_forceobjectimposters", "Force use of object imposters", CVar_bool, &FORCE_OBJECT_IMPOSTERS);
		CONSOLE.RegisterVariable("cg_imposterfadestart", "Distance at which imposters start to fade in", CVar_float, &IMPOSTER_FADE_START);
		CONSOLE.RegisterVariable("cg_imposterfadeend", "Distance at which imposters stop fading in", CVar_float, &IMPOSTER_FADE_END);
		CONSOLE.RegisterVariable("cg_meshlodbias", "Mesh LOD bias (use <1 to increase detail)", CVar_float, &MESH_LOD_BIAS);
		CONSOLE.RegisterVariable("cg_meshlodmedthreshold", "Mesh LOD high<->medium detail threshold", CVar_float, &MESH_LOD_MED_THRESHOLD);
		CONSOLE.RegisterVariable("cg_meshlodlowthreshold", "Mesh LOD medium<->low detail threshold", CVar_float, &MESH_LOD_LOW_THRESHOLD);
		CONSOLE.RegisterVariable("cg_meshlodignorezoom", "Ignore the zoom factor for LOD", CVar_bool, &MESH_LOD_IGNORE_ZOOM);
		CONSOLE.RegisterVariable("cg_snowlayerenable", "Enable or disable the snow layer on objects", CVar_bool, &SNOW_LAYER_ENABLE);
		CONSOLE.RegisterVariable("cg_meshtexturelodbias", "Mesh texture LOD bias", CVar_float, &MESH_TEXTURE_LOD_BIAS);
		CONSOLE.RegisterVariable("cg_meshsurfacelodbias", "Mesh surface LOD bias", CVar_float, &MESH_SURFACE_LOD_BIAS);
		sVariablesRegistered = true;
	}

	mUnknown24 = init->mUnknown404;

	if (init->mName[0])
		mMesh = CMESH::GetMesh(init->mName, init->mMeshFlags);
	else
	{
		SINT	n;
		if ((mThing) && ((n = mThing->GetRenderMesh()) != -1) && (n != -2))
			mMesh = ENGINE.GetGlobalMesh(n);
		else
			mMesh = ENGINE.GetDefaultMesh();
	}
	if (!mMesh)
#ifndef BEA_SEALED /* ce: 0391 */
	{
#ifdef CE_VERSION
		extern bool PortCeLayer();
		if (init->mName[0] && PortCeLayer())
			PortSessionLog(PORT_SESSION_GAME, true, "missing mesh fallback to default.msh: %s", init->mName);
#endif
#endif /* ce */
		mMesh = ENGINE.GetDefaultMesh();
#ifndef BEA_SEALED /* ce: 0391 */
	}
#endif /* ce */

	mRadius = mMesh->mRadius;
	mCueFactor = mMesh->mCueFactor;

	mPose = new(MEMTYPE_POSE) CMeshPose;
	if (!mPose)
	{
		TRACE("Warning : not enough thing heap for pose data!\n");
		mPose = NULL;
	}
	else
		mPose->Init(mMesh->mNumParts);

	// the mesh's effect emitters are the records whose names start with '_'
	mNumEffects = 0;
	SINT	i;
	for (i = 0; i < mMesh->GetNumEmitters(); i++)
	{
		char	name[256];
		SINT	id;
		mMesh->GetEmitterNameByID(i, name, &id);
		if (strlen(name) && (name[0] == '_'))
			mNumEffects++;
	}

	if (mNumEffects > 0)
	{
#line 117
		mEffectActive = new(MEMTYPE_RENDERTHING) bool[mNumEffects];
		mEffects = new(MEMTYPE_RENDERTHING) CParticleEffectLink*[mNumEffects];
		mEffectParts = new(MEMTYPE_RENDERTHING) SINT[mNumEffects];
		mEffectPartPointers = new(MEMTYPE_RENDERTHING) CMeshPart *[mNumEffects];
		mEffectIds = new(MEMTYPE_RENDERTHING) SINT[mNumEffects];
		mEffectTypes = new(MEMTYPE_RENDERTHING) CParticleDescriptor*[mNumEffects];

		if ((mEffectActive) && (mEffects) && (mEffectParts) && (mEffectPartPointers) && (mEffectIds))
		{
			SINT	n = 0;
			for (i = 0; i < mMesh->GetNumEmitters(); i++)
			{
				char	name[256];
				SINT	id;
				mMesh->GetEmitterNameByID(i, name, &id);
				if (strlen(name) && (name[0] == '_'))
				{
					mEffectParts[n] = i;
					mEffectActive[n] = false;
					mEffects[n] = NULL;
					mEffectPartPointers[n] = mMesh->GetEmitterSubpartByID(i);
					mEffectIds[n] = id;
					mEffectTypes[n] = PARTICLE_SET.FindByName(name + 1);
					n++;
				}
			}
		}
		else
		{
			TRACE("Warning : not enough thing heap for RTMesh effects\n");
			mNumEffects = 0;
		}
	}
	else
	{
		mEffectActive = NULL;
		mEffects = NULL;
		mEffectParts = NULL;
		mEffectPartPointers = NULL;
		mEffectIds = NULL;
		mEffectTypes = NULL;
	}

	mNextRendered = NULL;
	mPrevRendered = NULL;
	mImposter = NULL;
	if (mThing)
	{
		if (mThing->GetCanBeImpostered())
			mImposter = CDXImposter::FindOrCreate(init, mMesh, 6, 1, mThing->GetImposterFrames(), mThing->GetImposterAnimMode(), 0);
	}
	else
		mImposter = CDXImposter::FindOrCreate(init, mMesh, 6, 1, 1, AM_NONE, 0);

	if (mImposter)
#line 178
		mImposterState = new(MEMTYPE_IMPOSTER) UBYTE;
	else
		mImposterState = NULL;
}

//******************************************************************************************
CRTMesh::~CRTMesh()	// FUNCTION: 0x004dc950
{
	if (mNextRendered)
		mNextRendered->mPrevRendered = mPrevRendered;
	if (mPrevRendered)
		mPrevRendered->mNextRendered = mNextRendered;
	if (sRenderedLastFrame == this)
		sRenderedLastFrame = mNextRendered;
	if (sRenderedThisFrame == this)
		sRenderedThisFrame = mNextRendered;

	for (SINT i = 0; i < mNumEffects; i++)
	{
		if (mEffects[i])
		{
			mEffects[i]->Stop(FALSE);
			delete mEffects[i];
			mEffects[i] = NULL;
		}
	}

	SAFE_DELETE(mPose);
	SAFE_DELETE(mImposterState);
	if (mMesh)
	{
		mMesh->Release();
		mMesh = NULL;
	}
	SAFE_DELETE(mEffects);
	SAFE_DELETE(mEffectParts);
	SAFE_DELETE(mEffectIds);
	SAFE_DELETE(mEffectActive);
	SAFE_DELETE(mEffectPartPointers);
	SAFE_DELETE(mEffectTypes);
}

// FUNCTION: 0x004dcaf0 ?GetRTRadius@CRTMesh@@UAEMXZ
// FUNCTION: 0x004dcb00 ??1CMeshPose@@QAE@XZ
// FUNCTION: 0x004dcb70 ??_GCRTMesh@@UAEPAXI@Z

//******************************************************************************************
void CRTMesh::CreatePolyBuckets()	// FUNCTION: 0x004dcb90
{
	if (mMesh)
		mMesh->BuildAllPolyBuckets();
}

//******************************************************************************************
// The level of detail is RenderImposter's expression, the bias called inside it: retail keeps the square root's
// store (004dcce9). The LOD test reads mMesh, so the lower LOD is read again after the comparisons (004dcdb3).
void CRTMesh::Render(DWORD flags)	// FUNCTION: 0x004dcba0
{
#ifndef BEA_SEALED /* ce: 0208 */
	const bool ce_full_models = !gMirrorPass && CeUnitModelsQualityEnabled();
#endif /* ce */
	// move to the head of this frame's list
	if (mNextRendered)
		mNextRendered->mPrevRendered = mPrevRendered;
	if (mPrevRendered)
		mPrevRendered->mNextRendered = mNextRendered;
	if (sRenderedLastFrame == this)
		sRenderedLastFrame = mNextRendered;
	if (sRenderedThisFrame == this)
		sRenderedThisFrame = mNextRendered;
	mNextRendered = sRenderedThisFrame;
	mPrevRendered = NULL;
	if (sRenderedThisFrame)
		sRenderedThisFrame->mPrevRendered = this;
	sRenderedThisFrame = this;

	FVector	pos = ENGINE.GetCamera()->GetPos();
	float	zoom = ENGINE.GetCamera()->GetZoom();
	if (MESH_LOD_IGNORE_ZOOM)
		zoom = 1.0f;
	FVector	thing_pos;	// declared then assigned, here and in RenderImposter: Stuart's occasional habit (thing.cpp:462, :482); direct initialisation loses both (004dcba0, 004dcea0)
	thing_pos = mThing->GetRenderPos();
	pos = pos - thing_pos;
#ifndef BEA_SEALED /* ce: 0351 */
	// Port (patch 0351): retail squares the distance as (Z*Z + Y*Y) + X*X here (004dcca0, 004dcf4a); MagnitudeSq sums
	// (X*X + Y*Y) + Z*Z.
	float	dist = ((pos.Z * pos.Z) + (pos.Y * pos.Y)) + (pos.X * pos.X);
#else
	float	dist = pos.MagnitudeSq();
#endif /* ce */
	float	radius = GetBoundingBox()->mRadius;
#ifndef BEA_SEALED /* ce: 0257 */
#ifdef CE_VERSION
	radius *= mThing->GetRenderScale();	// Port (patch 0257): an enlarged exhibit picks its detail and imposter by the size it is drawn at
#endif
#endif /* ce */
	float	lod = (dist = (float)sqrt(dist)) / radius * mThing->GetRenderImposterBias() * MESH_LOD_BIAS * zoom;

#ifndef BEA_SEALED /* ce: 0208 */
	BOOL	near_enough = ce_full_models || (((!FORCE_OBJECT_IMPOSTERS) && (lod < IMPOSTER_FADE_END)));
#else
	BOOL	near_enough = ((!FORCE_OBJECT_IMPOSTERS) && (lod < IMPOSTER_FADE_END));
#endif /* ce */
	if ((!mImposter) | near_enough)	// STAND-IN (control-flow): bitwise or; `||` loses 004dcba0
	{
		FVector	offset = ZERO_FVECTOR;
		FMatrix	ori = ID_FMATRIX;

		SINT	alpha = 255 - (SINT)(((lod - IMPOSTER_FADE_START) * 255.0f) / (IMPOSTER_FADE_END - IMPOSTER_FADE_START));
#ifndef BEA_SEALED /* ce: 0208 */
		if (ce_full_models) alpha = 255; // Remove only the distance fade.
#endif /* ce */
		if ((alpha > 255) || (!mImposter))
			alpha = 255;

		CMESH	*mesh = mMesh;
#ifndef BEA_SEALED /* ce: 0208 */
		if (!ce_full_models && (mMesh->mNextInChain))
#else
		if (mMesh->mNextInChain)
#endif /* ce */
		{
			if (lod > MESH_LOD_MED_THRESHOLD)
				mesh = mesh->mNextInChain;
			if ((lod > MESH_LOD_LOW_THRESHOLD) && (mesh->mNextInChain))
				mesh = mesh->mNextInChain;
		}

		// After push edi at 004dcd57, retail [esp+0xc] at 004dcdcc is the
		// camera zoom stored at 004dcc2b, not the distance temporary.
		SINT	detail = (SINT)(100.0f - MESH_SURFACE_LOD_BIAS / (zoom * 10.0f) * lod);
		if (detail < 0)
			detail = 0;
		else if (detail > 100)
			detail = 100;
#ifndef BEA_SEALED /* ce: 0208 */
		if (ce_full_models) detail = 100;
		if (!gMirrorPass && mesh != mMesh) CeModelQualityCount(CE_MODEL_REDUCED_MESH);
#endif /* ce */
		MESH_SURFACE_DETAIL = detail;
#ifndef BEA_SEALED /* ce: 0208 */
		CeModelQualityCount(CE_MODEL_MESH);
#endif /* ce */
		CMeshRenderer::Render(&offset, &ori, mesh, mThing, this, mUnknown24, false, flags);
		MESH_SURFACE_DETAIL = 100;

		// Retail dispatches IRenderableThing slot 24 here (004dce40/004dce4c).
		// The snow-density identity is established by the console binding and pass use.
		if ((SNOW_LAYER_ENABLE) && (mThing->GetSnowDensity()))
		{
			RENDERINFO.mSnowDensity = mThing->GetSnowDensity();
#ifndef BEA_SEALED /* ce: 0208 */
			CeModelQualityCount(CE_MODEL_MESH);
#endif /* ce */
			CMeshRenderer::Render(&offset, &ori, mesh, mThing, this, mUnknown24, false, 0x10);
		}

		if (alpha != 255)
			MESH_ALPHA = 255;
	}
}

//******************************************************************************************
void CRTMesh::RenderImposter()	// FUNCTION: 0x004dcea0
{
#ifndef BEA_SEALED /* ce: 0208 */
	if (!gMirrorPass && CeUnitModelsQualityEnabled()) return;
#endif /* ce */
	FVector	pos = ENGINE.GetCamera()->GetPos();
	float	zoom = ENGINE.GetCamera()->GetZoom();
	if (MESH_LOD_IGNORE_ZOOM)
		zoom = 1.0f;
	FVector	thing_pos;
	thing_pos = mThing->GetRenderPos();
	pos = pos - thing_pos;
#ifndef BEA_SEALED /* ce: 0351 */
	// Port (patch 0351): retail squares the distance as (Z*Z + Y*Y) + X*X here (004dcca0, 004dcf4a); MagnitudeSq sums
	// (X*X + Y*Y) + Z*Z.
	float	dist = ((pos.Z * pos.Z) + (pos.Y * pos.Y)) + (pos.X * pos.X);
#else
	float	dist = pos.MagnitudeSq();
#endif /* ce */
	float	radius = GetBoundingBox()->mRadius;
#ifndef BEA_SEALED /* ce: 0257 */
#ifdef CE_VERSION
	radius *= mThing->GetRenderScale();	// Port (patch 0257): an enlarged exhibit picks its detail and imposter by the size it is drawn at
#endif
#endif /* ce */
	float	lod = (dist = (float)sqrt(dist)) / radius * mThing->GetRenderImposterBias() * MESH_LOD_BIAS * zoom;
	if (mImposter)
	{
		BOOL	far_enough = (lod > IMPOSTER_FADE_START);
		BOOL	forced = (CMeshRenderer::mRenderMode == 4) | FORCE_OBJECT_IMPOSTERS;	// retail's bitwise or, here and in the test below (004dcfe3 or eax,edx; 004dcfe7 or edx,ecx)
		if (forced | far_enough)
		{
			SINT	alpha = (SINT)((lod - IMPOSTER_FADE_START) * 255.0f / (IMPOSTER_FADE_END - IMPOSTER_FADE_START));
			if ((forced) || (alpha > 255))
				alpha = 255;
			if (MESH_ALPHA != 255)
				alpha = alpha * MESH_ALPHA / 255;
			if (alpha > 255)
				alpha = 255;
			else if (alpha <= 0)
				return;

			SINT	frame = 0;
			if ((mImposter->mAnimated) && (mThing->GetRenderAnimation()) && (mThing->GetRenderAnimation() != 3))
			{
				SINT	frames = mImposter->mNumFrames;
				frame = ((SINT)(mThing->GetRenderFrame() * frames)) % frames;
			}
#ifndef BEA_SEALED /* ce: 0208 */
			if (!gMirrorPass) CeModelQualityCount(CE_MODEL_IMPOSTOR);
#endif /* ce */
			mImposter->Render(mThing, alpha, frame);
		}
	}
}

//******************************************************************************************
// The meshes rendered last frame and not this one lose their effects.
void CRTMesh::UpdateRenderLists()	// FUNCTION: 0x004dd0c0
{
	while (sRenderedLastFrame)
	{
		CRTMesh	*rt = sRenderedLastFrame;
		for (SINT i = 0; i < rt->mNumEffects; i++)
		{
			if (rt->mEffects[i])
			{
				rt->mEffects[i]->Stop(FALSE);
				delete rt->mEffects[i];
				rt->mEffects[i] = NULL;
			}
		}
		rt->mPrevRendered = NULL;
		sRenderedLastFrame = rt->mNextRendered;
		rt->mNextRendered = NULL;
	}
	sRenderedLastFrame = sRenderedThisFrame;
	sRenderedThisFrame = NULL;
}

//******************************************************************************************
void CRTMesh::GetRTEmitter(char *name, SINT index, FVector &pos, FMatrix &ori, BOOL a, BOOL b)	// FUNCTION: 0x004dd160
{
	pos = ZERO_FVECTOR;
	ori = ID_FMATRIX;
	if (mMesh)
	{
		CMeshPart	*part = mMesh->GetEmitterSubpart(name, index);
		if (part)
			CMeshPart::EvaluatePose(this, mThing, part, &pos, &ori, a, b);
	}
}

//******************************************************************************************
void CRTMesh::GetMovieCameraPosition(FMatrix *ori, FVector *pos, float *fov, IRenderableThing *thing)	// FUNCTION: 0x004dd1e0
{
	if (mMesh)
	{
		SINT	frame;
		if ((thing) && (mMesh->mNumAnimModes))
		{
			SINT	anim = thing->GetRealAnimIndex();
			if (anim >= 0)
			{
				CAnimMode	*a = &mMesh->mAnimModes[anim];
				frame = (SINT)floor(thing->GetRenderFrame() * a->mFrameScaler) + a->mStart;
			}
			else
				frame = 0;
		}
		else
			frame = 0;

		CMeshPart	*part = mMesh->GetMovieCameraSubpart(frame);
		if (part)
		{
			SINT	f = frame % part->mNumVFrames;
			part->GetWorldTransforms(f, 0, 0, thing, ori, pos, 0, TRUE, 0);
			*fov = part->mHFrameFOVs[part->mVHFrameMap[f]];
			return;
		}
	}

	ori->Row[0] = FVector(1.0f, 0.0f, 0.0f);
	ori->Row[1] = FVector(0.0f, 1.0f, 0.0f);
	ori->Row[2] = FVector(0.0f, 0.0f, 1.0f);
	pos->X = 0;
	pos->Y = 0;
	pos->Z = 0;
	*fov = 90.0f;
}

//******************************************************************************************
SINT CRTMesh::GetMovieCameraNumber(IRenderableThing *thing)	// FUNCTION: 0x004dd370
{
	if (mMesh)
	{
		SINT	frame;
		if ((thing) && (mMesh->mNumAnimModes))
		{
			SINT	anim = thing->GetRealAnimIndex();
			if (anim >= 0)
			{
				CAnimMode	*a = &mMesh->mAnimModes[anim];
				frame = (SINT)floor(thing->GetRenderFrame() * a->mFrameScaler) + a->mStart;
			}
			else
				frame = 0;
		}
		else
			frame = 0;

		CMeshPart	*part = mMesh->GetMovieCameraSubpart(frame);
		if (part)
			return part->mPartNumber;
	}
	return 0;
}

//******************************************************************************************
// STAND-IN (control-flow): two zero returns (the early one on part and the last) are what give retail its zero register (xor edi,edi);
// one shared return loses 004dd400. The
// blocks now match, and the float sums of ori * vertex and the pop of esi still schedule a few instructions apart.
FVector CRTMesh::GetRandomSurfacePoint(SINT frame)	// FUNCTION: 0x004dd400
{
	if (mMesh)
	{
		CMeshPart	*part = NULL;
		FVector		vertex = mMesh->GetRandomVertexPos(&part);
		if (!part)
			return FVector(0, 0, 0);
		FMatrix	ori;
		FVector	offset;
		part->GetWorldTransforms(frame, frame, 0, mThing, &ori, &offset, 0, TRUE, 0);
#ifndef BEA_SEALED /* ce: 0338 */
		// Port: retail's row orders (004dd440..004dd4b4): X (Z + Y) + X, Y and Z (X + Z) + Y
		FVector	result(
			(((ori.Row[0].Z * vertex.Z) + (ori.Row[0].Y * vertex.Y)) + (ori.Row[0].X * vertex.X)) + offset.X,
			(((ori.Row[1].X * vertex.X) + (ori.Row[1].Z * vertex.Z)) + (ori.Row[1].Y * vertex.Y)) + offset.Y,
			(((ori.Row[2].X * vertex.X) + (ori.Row[2].Z * vertex.Z)) + (ori.Row[2].Y * vertex.Y)) + offset.Z);
#else
		FVector	result = ori * vertex + offset;
#endif /* ce */
#ifndef BEA_SEALED /* ce: 0154 */
#ifndef CE_NETWORK_OFF
		{	// port (lockstep co-op, tests): the chosen vertex, the part's transform and the point they give, for the per-tick trace
			float v[3] = {vertex.X, vertex.Y, vertex.Z}, o[9] = {ori.Row[0].X, ori.Row[0].Y, ori.Row[0].Z, ori.Row[1].X, ori.Row[1].Y, ori.Row[1].Z, ori.Row[2].X, ori.Row[2].Y, ori.Row[2].Z};
			float f[3] = {offset.X, offset.Y, offset.Z}, r[3] = {result.X, result.Y, result.Z};
			CE_LockstepTraceSurface(v, part->mPartNumber, o, f, r);
			FVector	rp = mThing ? mThing->GetRenderPos() : FVector(0, 0, 0);
			FMatrix	ro = mThing ? mThing->GetRenderOrientation() : ID_FMATRIX;
			float ip[3] = {rp.X, rp.Y, rp.Z}, io[9] = {ro.Row[0].X, ro.Row[0].Y, ro.Row[0].Z, ro.Row[1].X, ro.Row[1].Y, ro.Row[1].Z, ro.Row[2].X, ro.Row[2].Y, ro.Row[2].Z};
			CE_LockstepTraceSurfaceInputs(ip, io, mThing ? mThing->GetRenderFrame() : 0.0f, mThing && mThing->GetMotionController() ? 1 : 0);
		}
#endif
#endif /* ce */
		return result;
	}
	return FVector(0, 0, 0);
}

//******************************************************************************************
SINT CRTMesh::FindEffect(CMeshPart *part)	// FUNCTION: 0x004dd510
{
	for (SINT i = 0; i < mNumEffects; i++)
		if (mEffectPartPointers[i] == part)
			return i;
	return -1;
}

bool CRTMesh::GetEffectActive(SINT n)	// FUNCTION: 0x004dd540
{
	return mEffectActive[n];
}

SINT CRTMesh::GetEffectPart(SINT n)	// FUNCTION: 0x004dd550
{
	return mEffectParts[n];
}

SINT CRTMesh::GetEffectId(SINT n)	// FUNCTION: 0x004dd560
{
	return mEffectIds[n];
}

void *CRTMesh::GetEffect(SINT n)	// FUNCTION: 0x004dd570
{
	return mEffects[n];
}

void CRTMesh::SetEffectActive(SINT n, bool on)	// FUNCTION: 0x004dd580
{
	mEffectActive[n] = on;
}

void CRTMesh::SetEffect(SINT n, void *effect)	// FUNCTION: 0x004dd5a0
{
	mEffects[n] = (CParticleEffectLink *)effect;
}

//******************************************************************************************
// Nothing to update (CThing::UpdatePosition jumps here); the empty body is folded into the shared one (/OPT:ICF).

// FUNCTION: 0x0040c640
void CRTMesh::UpdatePosition()
{
}

// Inline functions from headers that this object emits; its vtables and matched code place them.
// FUNCTION: 0x004db8a0 ?GetPartBoundingBox@CRTMesh@@UAEPAVCBoundingBox@@H@Z
// FUNCTION: 0x004db9f0 ?GetFrameIncrement@CRTMesh@@UAEMW4EAnimMode@@PAH@Z
