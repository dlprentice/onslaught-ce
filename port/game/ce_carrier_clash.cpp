// SPDX-License-Identifier: GPL-3.0-only
// Standalone clean-room Carrier Clash (F.S. Venturer vs. Fenrir) mission
// director, lifecycle, 9-slice HUD strip, and ce_hooks integration.
#ifdef CE_VERSION

#include "common.h"
#include "Career.h"
#include "frontend.h"
#include "game.h"
#include "GameInterface.h"
#include "PauseMenu.h"
#include "world.h"
#include "unit.h"
#include "component.h"
#include "weapon.h"
#include "squad.h"
#include "InitThing.h"
#include "WorldPhysicsManager.h"
#include "Platform.h"
#include "ltshell.h"
#include "renderinfo.h"
#include "BattleEngine.h"
#include "player.h"
#include "ce_carrier_clash.h"
#include "ce_entity_handles.h"
#include "ce_modes.h"
#include "ce_photo.h"
#include "../platform/common/portlog.h"

#include <cmath>
#include <cstdio>
#include <cstring>

bool PortCeMenus();
bool PortCeLayer();
bool PortCeAuthoringSessionAllowed() noexcept;
bool PortCeCmdMapOpen() __attribute__((weak));
extern "C" bool PortCeMuseumActive(void) __attribute__((weak));
extern "C" bool PortCeMuseumVisitActive(void) __attribute__((weak));
extern "C" bool PortCeEditorActive(void) __attribute__((weak));
extern "C" bool PortCeLivingSandboxActive(void) __attribute__((weak));
extern "C" bool PortCeFlagshipDuelActive(void) __attribute__((weak));
extern "C" int PortCePlayUnitShowsBattleline(int viewpoint) __attribute__((weak));
extern "C" int PortCePlayUnitOwnsPilot(int player) __attribute__((weak));

namespace {

CeCarrierClashDirector gDirector;
bool gArmed = false;
bool gLoadRefused = false;
bool gPendingNotice = false;
const char *gMessage = "Carrier Clash could not be started. Your career is unchanged.";
const char *gNotice = NULL;

unsigned char gCareerSnapshot[sizeof(CCareer)];
bool gCareerSnapshotHeld = false;
bool gP0StasisApplied = false;
bool gOutcomeShieldApplied = false;

constexpr float kCeCcFenrirHullLife = 7500.0f;
constexpr float kCeCcMarshallHullLife = 500.0f;
constexpr float kCeCcMarshallShields = 150.0f;
constexpr float kCeCcMarshallShieldRegen = 0.05f;
constexpr float kCeCcMarshallStallSec = 70.0f;

CeEntityHandle gMarshallHandles[2] = {kCeEntityHandleInvalid, kCeEntityHandleInvalid};
int gMarshallWaypointIdx[2] = {1, 1};
float gMarshallStallSec[2] = {0.0f, 0.0f};
bool gFenrirMainGunUnlocked = false;
char gEventBannerText[80] = {};
float gEventBannerTimer = 0.0f;

void TriggerEventBanner(const char *text, float durationSec) {
	if (!text || !text[0] || !(durationSec > 0.0f)) return;
	std::snprintf(gEventBannerText, sizeof(gEventBannerText), "%s", text);
	gEventBannerTimer = durationSec;
}

// Saves and restores every shared physics record modified during Carrier Clash
// so retail campaign missions keep exact stock parameters on level exit/cancel.
struct CeCcPhysicsRestore {
	bool applied;
	bool hasFenrirLife;
	float fenrirLife;
	bool hasFenrir2Life;
	float fenrir2Life;
	bool hasMarshallLife;
	float marshallLife;

	bool hasBeamTurret;
	float beamMaxTargetRange;
	float beamTurnRate;
	float beamTurretTurnRate;
	float beamCompPriority;

	bool hasBeamMode;
	float beamMaxTargetHeight;

	bool hasBlasterTurret;
	float blasterMaxTargetRange;
	float blasterTurnRate;
	float blasterTurretTurnRate;

	bool hasBlasterMode;
	float blasterMaxRange;

	bool hasBlasterRound;
	float blasterLifeSpan;

	bool hasFenrirGunTurret;
	float fenrirGunMaxTargetRange;

	bool hasFenrirGunMode;
	float fenrirGunMaxRange;

	bool hasBullet20Round;
	float bullet20LifeSpan;

	bool hasFenrirBeamMode;
	float fenrirBeamMaxRange;
	float fenrirBeamMaxDeflection;

	bool hasNavalPulseTurret;
	float navalPulseMaxTargetRange;

	bool hasNavalPulseMode;
	float navalPulseMaxTargetHeight;
	float navalPulseMaxRange;

	bool hasNavalBlasterTurret;
	float navalBlasterMaxTargetRange;

	bool hasM6NBlasterMode;
	float m6nBlasterMaxRange;

	void Apply() {
		CUnitData *fenrir = UPhysicsManager::GetUnitData(const_cast<char *>("Fenrir"));
		CUnitData *fenrir2 = UPhysicsManager::GetUnitData(const_cast<char *>("Fenrir 2"));
		CUnitData *marshall = UPhysicsManager::GetUnitData(const_cast<char *>("FSV Marshall"));
		CUnitData *beamTurret = UPhysicsManager::GetComponentData(const_cast<char *>("Carrier Beam Turret"));
		CWeaponModeData *beamMode = UPhysicsManager::GetWeaponModeData(const_cast<char *>("Carrier Beam Laser"));
		CUnitData *blasterTurret = UPhysicsManager::GetComponentData(const_cast<char *>("Carrier Blaster Turret"));
		CWeaponModeData *blasterMode = UPhysicsManager::GetWeaponModeData(const_cast<char *>("Carrier Blaster"));
		CRoundData *blasterRound = UPhysicsManager::GetRoundData(const_cast<char *>("Blaster"));
		CUnitData *fenrirGunTurret = UPhysicsManager::GetComponentData(const_cast<char *>("Fenrir Gun Turret"));
		CWeaponModeData *fenrirGunMode = UPhysicsManager::GetWeaponModeData(const_cast<char *>("Turret Vulcan Cannon Fenrir"));
		CRoundData *bullet20Round = UPhysicsManager::GetRoundData(const_cast<char *>("Bullet 20mm"));
		CWeaponModeData *fenrirBeamMode = UPhysicsManager::GetWeaponModeData(const_cast<char *>("Fenrir Beam Laser"));
		CUnitData *navalPulseTurret = UPhysicsManager::GetComponentData(const_cast<char *>("Naval Pulse Turret"));
		CWeaponModeData *navalPulseMode = UPhysicsManager::GetWeaponModeData(const_cast<char *>("Naval Pulse Cannon"));
		CUnitData *navalBlasterTurret = UPhysicsManager::GetComponentData(const_cast<char *>("Naval Blaster Turret"));
		CWeaponModeData *m6nBlasterMode = UPhysicsManager::GetWeaponModeData(const_cast<char *>("M6N Blaster"));

		if (!applied) {
			if (fenrir) { hasFenrirLife = true; fenrirLife = fenrir->mUnknownC0; }
			if (fenrir2) { hasFenrir2Life = true; fenrir2Life = fenrir2->mUnknownC0; }
			if (marshall) { hasMarshallLife = true; marshallLife = marshall->mUnknownC0; }
			if (beamTurret) {
				hasBeamTurret = true;
				beamMaxTargetRange = beamTurret->mMaxTargetRange;
				beamTurnRate = beamTurret->mTurnRate;
				beamTurretTurnRate = beamTurret->mUnknownBC;
				beamCompPriority = beamTurret->mAttackPriority[6];
			}
			if (beamMode) { hasBeamMode = true; beamMaxTargetHeight = beamMode->mUnknown70; }
			if (blasterTurret) {
				hasBlasterTurret = true;
				blasterMaxTargetRange = blasterTurret->mMaxTargetRange;
				blasterTurnRate = blasterTurret->mTurnRate;
				blasterTurretTurnRate = blasterTurret->mUnknownBC;
			}
			if (blasterMode) { hasBlasterMode = true; blasterMaxRange = blasterMode->mMaxRange; }
			if (blasterRound) { hasBlasterRound = true; blasterLifeSpan = blasterRound->mLifeSpan; }
			if (fenrirGunTurret) {
				hasFenrirGunTurret = true;
				fenrirGunMaxTargetRange = fenrirGunTurret->mMaxTargetRange;
			}
			if (fenrirGunMode) { hasFenrirGunMode = true; fenrirGunMaxRange = fenrirGunMode->mMaxRange; }
			if (bullet20Round) { hasBullet20Round = true; bullet20LifeSpan = bullet20Round->mLifeSpan; }
			if (fenrirBeamMode) {
				hasFenrirBeamMode = true;
				fenrirBeamMaxRange = fenrirBeamMode->mMaxRange;
				fenrirBeamMaxDeflection = fenrirBeamMode->mMaxDeflection;
			}
			if (navalPulseTurret) {
				hasNavalPulseTurret = true;
				navalPulseMaxTargetRange = navalPulseTurret->mMaxTargetRange;
			}
			if (navalPulseMode) {
				hasNavalPulseMode = true;
				navalPulseMaxTargetHeight = navalPulseMode->mUnknown70;
				navalPulseMaxRange = navalPulseMode->mMaxRange;
			}
			if (navalBlasterTurret) {
				hasNavalBlasterTurret = true;
				navalBlasterMaxTargetRange = navalBlasterTurret->mMaxTargetRange;
			}
			if (m6nBlasterMode) { hasM6NBlasterMode = true; m6nBlasterMaxRange = m6nBlasterMode->mMaxRange; }
			applied = true;
		}

		if (fenrir) fenrir->mUnknownC0 = kCeCcFenrirHullLife;
		if (fenrir2) fenrir2->mUnknownC0 = kCeCcFenrirHullLife;
		if (marshall) marshall->mUnknownC0 = kCeCcMarshallHullLife;
		if (beamTurret) {
			beamTurret->mMaxTargetRange = 240.0f;
			beamTurret->mTurnRate = 0.05f;
			beamTurret->mUnknownBC = 0.06f;
			beamTurret->mAttackPriority[6] = 2.0f;
		}
		if (beamMode) beamMode->mUnknown70 = 200.0f;
		if (blasterTurret) {
			blasterTurret->mMaxTargetRange = 220.0f;
			blasterTurret->mTurnRate = 0.06f;
			blasterTurret->mUnknownBC = 0.08f;
		}
		if (blasterMode) blasterMode->mMaxRange = 205.0f;
		if (blasterRound) blasterRound->mLifeSpan = 4.8f;
		if (fenrirGunTurret) fenrirGunTurret->mMaxTargetRange = 210.0f;
		if (fenrirGunMode) fenrirGunMode->mMaxRange = 200.0f;
		if (bullet20Round) bullet20Round->mLifeSpan = 4.2f;
		if (fenrirBeamMode) {
			fenrirBeamMode->mMaxRange = 230.0f;
			fenrirBeamMode->mMaxDeflection = -0.45f;
		}
		if (navalPulseTurret) navalPulseTurret->mMaxTargetRange = 240.0f;
		if (navalPulseMode) {
			navalPulseMode->mUnknown70 = 120.0f;
			navalPulseMode->mMaxRange = 235.0f;
		}
		if (navalBlasterTurret) navalBlasterTurret->mMaxTargetRange = 200.0f;
		if (m6nBlasterMode) m6nBlasterMode->mMaxRange = 185.0f;
	}

	void Restore() {
		if (!applied) return;
		if (hasFenrirLife) {
			if (CUnitData *d = UPhysicsManager::GetUnitData(const_cast<char *>("Fenrir")))
				d->mUnknownC0 = fenrirLife;
		}
		if (hasFenrir2Life) {
			if (CUnitData *d = UPhysicsManager::GetUnitData(const_cast<char *>("Fenrir 2")))
				d->mUnknownC0 = fenrir2Life;
		}
		if (hasMarshallLife) {
			if (CUnitData *d = UPhysicsManager::GetUnitData(const_cast<char *>("FSV Marshall")))
				d->mUnknownC0 = marshallLife;
		}
		if (hasBeamTurret) {
			if (CUnitData *d = UPhysicsManager::GetComponentData(const_cast<char *>("Carrier Beam Turret"))) {
				d->mMaxTargetRange = beamMaxTargetRange;
				d->mTurnRate = beamTurnRate;
				d->mUnknownBC = beamTurretTurnRate;
				d->mAttackPriority[6] = beamCompPriority;
			}
		}
		if (hasBeamMode) {
			if (CWeaponModeData *m = UPhysicsManager::GetWeaponModeData(const_cast<char *>("Carrier Beam Laser")))
				m->mUnknown70 = beamMaxTargetHeight;
		}
		if (hasBlasterTurret) {
			if (CUnitData *d = UPhysicsManager::GetComponentData(const_cast<char *>("Carrier Blaster Turret"))) {
				d->mMaxTargetRange = blasterMaxTargetRange;
				d->mTurnRate = blasterTurnRate;
				d->mUnknownBC = blasterTurretTurnRate;
			}
		}
		if (hasBlasterMode) {
			if (CWeaponModeData *m = UPhysicsManager::GetWeaponModeData(const_cast<char *>("Carrier Blaster")))
				m->mMaxRange = blasterMaxRange;
		}
		if (hasBlasterRound) {
			if (CRoundData *r = UPhysicsManager::GetRoundData(const_cast<char *>("Blaster")))
				r->mLifeSpan = blasterLifeSpan;
		}
		if (hasFenrirGunTurret) {
			if (CUnitData *d = UPhysicsManager::GetComponentData(const_cast<char *>("Fenrir Gun Turret")))
				d->mMaxTargetRange = fenrirGunMaxTargetRange;
		}
		if (hasFenrirGunMode) {
			if (CWeaponModeData *m = UPhysicsManager::GetWeaponModeData(const_cast<char *>("Turret Vulcan Cannon Fenrir")))
				m->mMaxRange = fenrirGunMaxRange;
		}
		if (hasBullet20Round) {
			if (CRoundData *r = UPhysicsManager::GetRoundData(const_cast<char *>("Bullet 20mm")))
				r->mLifeSpan = bullet20LifeSpan;
		}
		if (hasFenrirBeamMode) {
			if (CWeaponModeData *m = UPhysicsManager::GetWeaponModeData(const_cast<char *>("Fenrir Beam Laser"))) {
				m->mMaxRange = fenrirBeamMaxRange;
				m->mMaxDeflection = fenrirBeamMaxDeflection;
			}
		}
		if (hasNavalPulseTurret) {
			if (CUnitData *d = UPhysicsManager::GetComponentData(const_cast<char *>("Naval Pulse Turret")))
				d->mMaxTargetRange = navalPulseMaxTargetRange;
		}
		if (hasNavalPulseMode) {
			if (CWeaponModeData *m = UPhysicsManager::GetWeaponModeData(const_cast<char *>("Naval Pulse Cannon"))) {
				m->mUnknown70 = navalPulseMaxTargetHeight;
				m->mMaxRange = navalPulseMaxRange;
			}
		}
		if (hasNavalBlasterTurret) {
			if (CUnitData *d = UPhysicsManager::GetComponentData(const_cast<char *>("Naval Blaster Turret")))
				d->mMaxTargetRange = navalBlasterMaxTargetRange;
		}
		if (hasM6NBlasterMode) {
			if (CWeaponModeData *m = UPhysicsManager::GetWeaponModeData(const_cast<char *>("M6N Blaster")))
				m->mMaxRange = m6nBlasterMaxRange;
		}
		std::memset(this, 0, sizeof(*this));
	}
};

CeCcPhysicsRestore gPhysicsRestore = {};

void ResetMarshallTracking() {
	for (int i = 0; i < 2; ++i) {
		gMarshallHandles[i] = kCeEntityHandleInvalid;
		gMarshallWaypointIdx[i] = 1;
		gMarshallStallSec[i] = 0.0f;
	}
	gFenrirMainGunUnlocked = false;
	gEventBannerText[0] = '\0';
	gEventBannerTimer = 0.0f;
}

void ConfigureVenturerForClash(CUnit *venturer) {
	if (!venturer) return;
	// Disable hull-level AI so fighter orbits never hijack GoToPoint patrol;
	// child turret components remain AI_ON and fight across the strait.
	venturer->SetAIState(AI_OFF);
	venturer->ClearSpawners();

	ListIterator<CActiveReader<CUnit> > children(&venturer->mChildren);
	for (CActiveReader<CUnit> *child = children.First(); child; child = children.Next()) {
		CUnit *comp = child->ToRead();
		if (!comp) continue;
		comp->ClearSpawners();
		if (!comp->GetUnitData() || !comp->GetUnitData()->mName) continue;
		const char *cname = comp->GetUnitData()->mName;
		if (CeCarrierClashWorld::StrEqualsIgnoreCase(cname, "Carrier Beam Turret")) {
			ListIterator<CWeapon> weapons(&comp->mWeapons);
			for (CWeapon *w = weapons.First(); w; w = weapons.Next()) {
				w->mTargetTypes |= THING_TYPE_AIR_UNIT | THING_TYPE_COMPONENT | THING_TYPE_UNKNOWN_04000000;
			}
		} else if (CeCarrierClashWorld::StrEqualsIgnoreCase(cname, "Carrier Blaster Turret")) {
			ListIterator<CWeapon> weapons(&comp->mWeapons);
			for (CWeapon *w = weapons.First(); w; w = weapons.Next()) {
				w->mTargetTypes |= THING_TYPE_COMPONENT;
			}
		}
	}
}

void ConfigureFenrirForClash(CUnit *fenrir) {
	if (!fenrir) return;
	// Clear nexus invulnerability gate so broadsides and player strikes damage
	// Fenrir's 7500 HP hull cleanly through Acts I/II/III to destruction.
	fenrir->mUnknown228 = FALSE;
	fenrir->mLife = kCeCcFenrirHullLife;
	fenrir->SetAIState(AI_OFF);
	fenrir->ClearSpawners();

	ListIterator<CActiveReader<CUnit> > children(&fenrir->mChildren);
	for (CActiveReader<CUnit> *child = children.First(); child; child = children.Next()) {
		CUnit *comp = child->ToRead();
		if (!comp) continue;
		comp->ClearSpawners();
		if (!comp->GetUnitData() || !comp->GetUnitData()->mName) continue;
		const char *cname = comp->GetUnitData()->mName;
		if (CeCarrierClashWorld::StrEqualsIgnoreCase(cname, "Fenrir Main Gun")) {
			// Gate the nose super-beam until Act II and strip THING_TYPE_COMPONENT so
			// it fires capital salvos on southbound bow sweeps at Venturer and the
			// Battle Engine rather than one-shotting escort deck turrets.
			comp->SetAIState(AI_OFF);
			ListIterator<CWeapon> weapons(&comp->mWeapons);
			for (CWeapon *w = weapons.First(); w; w = weapons.Next()) {
				w->mTargetTypes = THING_TYPE_UNKNOWN_04000000 | THING_TYPE_BATTLE_ENGINE;
				w->SetActive(FALSE);
			}
		} else if (CeCarrierClashWorld::StrEqualsIgnoreCase(cname, "Fenrir Gun Turret")) {
			ListIterator<CWeapon> weapons(&comp->mWeapons);
			for (CWeapon *w = weapons.First(); w; w = weapons.Next()) {
				w->mTargetTypes |= THING_TYPE_COMPONENT;
			}
		}
	}
}

void ConfigureMarshallForClash(CUnit *marshall, CeEntityHandle handle) {
	if (!marshall) return;
	marshall->mLife = kCeCcMarshallHullLife;
	marshall->mMaxShields = kCeCcMarshallShields;
	marshall->mShields = kCeCcMarshallShields;
	marshall->mShieldRegeneration = kCeCcMarshallShieldRegen;
	marshall->SetAIState(AI_OFF);

	ListIterator<CActiveReader<CUnit> > children(&marshall->mChildren);
	for (CActiveReader<CUnit> *child = children.First(); child; child = children.Next()) {
		CUnit *comp = child->ToRead();
		if (!comp || !comp->GetUnitData() || !comp->GetUnitData()->mName) continue;
		if (CeCarrierClashWorld::StrEqualsIgnoreCase(comp->GetUnitData()->mName, "Naval Pulse Turret")) {
			ListIterator<CWeapon> weapons(&comp->mWeapons);
			for (CWeapon *w = weapons.First(); w; w = weapons.Next()) {
				w->mTargetTypes |= THING_TYPE_AIR_UNIT | THING_TYPE_COMPONENT;
			}
		}
	}

	int slot = (marshall->GetPos().Y < 260.0f) ? 0 : 1;
	if (gMarshallHandles[slot] != kCeEntityHandleInvalid) {
		slot = 1 - slot;
	}
	if (gMarshallHandles[slot] == kCeEntityHandleInvalid) {
		gMarshallHandles[slot] = handle;
		gMarshallWaypointIdx[slot] = 1;
		gMarshallStallSec[slot] = 0.0f;
		const float *wp = CeCarrierClashMarshallWaypoint(slot, 1);
		marshall->GoToPoint(FVector(wp[0], wp[1], wp[2]), FALSE);
	}
}

void UnlockFenrirMainGunIfNeeded(CUnit *fenrir) {
	if (gFenrirMainGunUnlocked || !fenrir || fenrir->IsDying() || fenrir->IsShuttingDown())
		return;
	if (gDirector.BattleAct() < 2)
		return;
	gFenrirMainGunUnlocked = true;
	TriggerEventBanner("WARNING - FENRIR MAIN GUN ONLINE", 4.5f);
	ListIterator<CActiveReader<CUnit> > children(&fenrir->mChildren);
	for (CActiveReader<CUnit> *child = children.First(); child; child = children.Next()) {
		CUnit *comp = child->ToRead();
		if (!comp || comp->IsDying() || comp->IsShuttingDown()) continue;
		if (!comp->GetUnitData() || !comp->GetUnitData()->mName) continue;
		if (CeCarrierClashWorld::StrEqualsIgnoreCase(comp->GetUnitData()->mName, "Fenrir Main Gun")) {
			comp->SetAIState(AI_ON);
			ListIterator<CWeapon> weapons(&comp->mWeapons);
			for (CWeapon *w = weapons.First(); w; w = weapons.Next()) {
				w->SetActive(TRUE);
			}
		}
	}
}

void UpdateMarshallEscortPatrols(float dt) {
	for (int slot = 0; slot < 2; ++slot) {
		if (gMarshallHandles[slot] == kCeEntityHandleInvalid) continue;
		CUnit *m = CeEntityHandleResolveUnit(gMarshallHandles[slot]);
		if (!m || m->IsDying() || m->IsShuttingDown() || m->GetLife() <= 0.0f) {
			gMarshallHandles[slot] = kCeEntityHandleInvalid;
			continue;
		}
		gMarshallStallSec[slot] += dt;
		const float *wp = CeCarrierClashMarshallWaypoint(slot, gMarshallWaypointIdx[slot]);
		const FVector pos = m->GetPos();
		const float dx = pos.X - wp[0];
		const float dy = pos.Y - wp[1];
		if ((dx * dx + dy * dy < kCeCcMarshallArrivalDist * kCeCcMarshallArrivalDist) ||
		    (gMarshallStallSec[slot] >= kCeCcMarshallStallSec)) {
			gMarshallWaypointIdx[slot] = (gMarshallWaypointIdx[slot] + 1) & 3;
			gMarshallStallSec[slot] = 0.0f;
			const float *nextWp = CeCarrierClashMarshallWaypoint(slot, gMarshallWaypointIdx[slot]);
			m->GoToPoint(FVector(nextWp[0], nextWp[1], nextWp[2]), FALSE);
		}
	}
}

float FenrirComponentBonusDamage(const char *compName) {
	if (!compName) return 0.0f;
	if (CeCarrierClashWorld::StrEqualsIgnoreCase(compName, "Fenrir Main Gun")) return 450.0f;
	if (CeCarrierClashWorld::StrEqualsIgnoreCase(compName, "Fenrir Engine") ||
	    CeCarrierClashWorld::StrEqualsIgnoreCase(compName, "Fenrir Engine 2")) return 300.0f;
	if (CeCarrierClashWorld::StrEqualsIgnoreCase(compName, "Fenrir Back Door") ||
	    CeCarrierClashWorld::StrEqualsIgnoreCase(compName, "Fenrir Front Door")) return 150.0f;
	if (CeCarrierClashWorld::StrEqualsIgnoreCase(compName, "Fenrir Gun Turret")) return 120.0f;
	if (CeCarrierClashWorld::StrEqualsIgnoreCase(compName, "Fenrir Plane Launcher")) return 100.0f;
	if (CeCarrierClashWorld::StrEqualsIgnoreCase(compName, "Fenrir Bomb Launcher")) return 75.0f;
	return 0.0f;
}

const char *FenrirComponentCalloutLabel(const char *compName) {
	if (!compName) return "SUBSYSTEM";
	if (CeCarrierClashWorld::StrEqualsIgnoreCase(compName, "Fenrir Main Gun")) return "MAIN GUN";
	if (CeCarrierClashWorld::StrEqualsIgnoreCase(compName, "Fenrir Engine") ||
	    CeCarrierClashWorld::StrEqualsIgnoreCase(compName, "Fenrir Engine 2")) return "ENGINE";
	if (CeCarrierClashWorld::StrEqualsIgnoreCase(compName, "Fenrir Back Door") ||
	    CeCarrierClashWorld::StrEqualsIgnoreCase(compName, "Fenrir Front Door")) return "HANGAR DOOR";
	if (CeCarrierClashWorld::StrEqualsIgnoreCase(compName, "Fenrir Gun Turret")) return "GUN TURRET";
	if (CeCarrierClashWorld::StrEqualsIgnoreCase(compName, "Fenrir Plane Launcher")) return "PLANE LAUNCHER";
	if (CeCarrierClashWorld::StrEqualsIgnoreCase(compName, "Fenrir Bomb Launcher")) return "BOMB LAUNCHER";
	return "SUBSYSTEM";
}

void ApplyFenrirComponentBonusDamage(CUnit *unit) {
	if (!unit || gDirector.Phase() != CE_CC_ACTIVE) return;
	CComponent *comp = static_cast<CComponent *>(unit);
	CUnit *parent = comp->mParent.ToRead();
	if (!parent || parent->IsDying() || parent->IsShuttingDown() || parent->GetLife() <= 0.0f)
		return;
	if (CeEntityHandleLookup(parent) != gDirector.FenrirHandle())
		return;
	CUnitData *cd = unit->GetUnitData();
	const char *cname = cd ? cd->mName : NULL;
	const float bonus = FenrirComponentBonusDamage(cname);
	if (bonus > 0.0f) {
		parent->Damage(bonus, unit, FALSE, -1);
		char callout[80];
		std::snprintf(callout, sizeof(callout), "FENRIR %s DESTROYED (-%d HULL)",
		              FenrirComponentCalloutLabel(cname), static_cast<int>(bonus + 0.5f));
		TriggerEventBanner(callout, 4.0f);
	}
}

bool IsP0DrivingOtherUnit() {
	return (PortCePlayUnitShowsBattleline && PortCePlayUnitShowsBattleline(0) != 0) ||
	       (PortCePlayUnitOwnsPilot && PortCePlayUnitOwnsPilot(0) != 0);
}

float ComputeCarrierClashUiScale(float vh) {
	const float hudScale = vh / 480.0f;
	return (hudScale >= 0.85f && hudScale <= 4.5f) ? hudScale : (hudScale < 0.85f ? 0.85f : 4.5f);
}

struct CeCcQuadVertex {
	float x, y, z, rhw;
	DWORD color;
};

void CaptureCareerSnapshot() {
	std::memcpy((void *)gCareerSnapshot, (const void *)&CAREER, sizeof(CCareer));
	gCareerSnapshotHeld = true;
}

void ClearCareerSnapshot() {
	gCareerSnapshotHeld = false;
}

void SetRefusal(const char *msg) {
	gMessage = (msg && msg[0]) ? msg : "Carrier Clash could not be started. Your career is unchanged.";
}

bool CanBeginSession() {
	if (!PortCeMenus() || !PortCeLayer()) return false;
	if (!FRONTEND.IsRunning()) return false;
	if (!PortCeAuthoringSessionAllowed()) return false;
	if (gArmed) return false;
	if (PortCeMuseumActive && PortCeMuseumActive()) return false;
	if (PortCeMuseumVisitActive && PortCeMuseumVisitActive()) return false;
	if (PortCeEditorActive && PortCeEditorActive()) return false;
	if (PortCeLivingSandboxActive && PortCeLivingSandboxActive()) return false;
	if (PortCeFlagshipDuelActive && PortCeFlagshipDuelActive()) return false;
	return true;
}

void UpdateP0PlayUnitStasis() {
	CPlayer *p0 = GAME.GetPlayer(0);
	CBattleEngine *be = p0 ? p0->GetBattleEngine() : NULL;
	if (!be) return;

	const bool drivingOther = IsP0DrivingOtherUnit();
	if (drivingOther) {
		const float maxLife = be->GetMaxLife();
		if (maxLife > 0.0f && be->mLife < maxLife) be->mLife = maxLife;
		if (be->mMaxShields > 0.0f && be->mShields < be->mMaxShields) be->mShields = be->mMaxShields;
		const float maxEnergy = be->GetMaxEnergy();
		if (maxEnergy > 0.0f && be->mEnergy < maxEnergy) be->mEnergy = maxEnergy;
		be->SetVelocity(FVector(0.0f, 0.0f, 0.0f));
		if (!gP0StasisApplied) {
			be->SetVulnerable(FALSE);
			gP0StasisApplied = true;
		}
		return;
	}

	if (gP0StasisApplied) {
		const bool outcomeHold = gOutcomeShieldApplied ||
			gDirector.Phase() == CE_CC_VICTORY ||
			(gDirector.Phase() == CE_CC_DEFEAT && !gDirector.OutcomeDeclared());
		if (!outcomeHold)
			be->SetVulnerable(TRUE);
		gP0StasisApplied = false;
	}
}

bool SpawnDynamicEscort(const CeCarrierClashSpawnOrder &order) {
	if (!order.unitName || CeCarrierClashWorld::IsForbiddenUnit(order.unitName))
		return false;
	CUnitData *stats = UPhysicsManager::GetUnitData(const_cast<char *>(order.unitName));
	if (!stats) return false;

	CUnitInitThing init;
	init.mPos = FVector(order.x, order.y, order.z);
	init.mYaw = order.yaw;
	init.mPitch = 0.0f;
	init.mRoll = 0.0f;
	init.mAllegiance = static_cast<EAllegiance>(order.allegiance);
	init.mActive = TRUE;
	init.mStats = stats;

	CSquad *squad = UPhysicsManager::SpawnSquad(stats->mBehaviour);
	if (squad) {
		CSquadInitThing sinit;
		sinit.Copy(&init);
		std::snprintf(sinit.mUnitName, sizeof(sinit.mUnitName), "%s", order.unitName);
		sinit.mAmount = 1;
		squad->mUnknown84 = TRUE;
		squad->Init(&sinit);
		return true;
	}

	const SINT unitIdx = UPhysicsManager::GetUnitIndex(const_cast<char *>(order.unitName));
	if (unitIdx < 0) return false;
	CThing *thing = UPhysicsManager::SpawnThing(unitIdx);
	if (!thing) return false;
	thing->Init(&init);
	return true;
}

// ---------------------------------------------------------------------------
// 9-slice HUD strip rendering (CE_HOOK_RENDER: strictly read-only on sim state)
// ---------------------------------------------------------------------------
unsigned LerpArgb(unsigned c0, unsigned c1, float t) {
	if (t <= 0.0f) return c0;
	if (t >= 1.0f) return c1;
	auto ch = [t](unsigned a, unsigned b) -> unsigned {
		const float v = float(a) + (float(b) - float(a)) * t;
		const int iv = int(v + 0.5f);
		return iv <= 0 ? 0u : (iv >= 255 ? 255u : unsigned(iv));
	};
	return (ch((c0 >> 24) & 0xffu, (c1 >> 24) & 0xffu) << 24) |
	       (ch((c0 >> 16) & 0xffu, (c1 >> 16) & 0xffu) << 16) |
	       (ch((c0 >> 8) & 0xffu, (c1 >> 8) & 0xffu) << 8) |
	       ch(c0 & 0xffu, c1 & 0xffu);
}

void BeginHudUntextured() {
	LT.STS(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
	LT.STS(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
	LT.STS(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
	LT.STS(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
	LT.SRS(D3DRS_LIGHTING, FALSE);
	LT.SRS(D3DRS_FOGENABLE, FALSE);
	LT.SRS(D3DRS_ALPHATESTENABLE, FALSE);
	LT.SRS(D3DRS_ALPHABLENDENABLE, TRUE);
	LT.SRS(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
	LT.SRS(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
	LT.SRS(D3DRS_ZENABLE, FALSE);
	LT.SRS(D3DRS_ZWRITEENABLE, FALSE);
	LT.SRS(D3DRS_ZFUNC, D3DCMP_ALWAYS);
	LT.SRS(D3DRS_CULLMODE, D3DCULL_NONE);
	LT.SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
}

void EndHudUntextured() {
	LT.STS(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
	LT.STS(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
	LT.STS(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
	LT.STS(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
	LT.SRS(D3DRS_CULLMODE, D3DCULL_CCW);
	LT.SRS(D3DRS_ALPHATESTENABLE, TRUE);
	LT.SRS(D3DRS_ZENABLE, TRUE);
	LT.SRS(D3DRS_ZWRITEENABLE, TRUE);
	LT.SRS(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
}

struct CeCcHudBatch {
	static constexpr int kMaxVerts = 2048;
	CeCcQuadVertex verts[kMaxVerts];
	int count;

	void Reset() { count = 0; }

	void Flush(LPDIRECT3DDEVICE9 dev) {
		if (dev && count >= 3) {
			dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, static_cast<UINT>(count / 3),
			                     verts, sizeof(CeCcQuadVertex));
		}
		count = 0;
	}

	void PushTri(LPDIRECT3DDEVICE9 dev, const CeCcQuadVertex &a,
	             const CeCcQuadVertex &b, const CeCcQuadVertex &c) {
		if (count + 3 > kMaxVerts) Flush(dev);
		verts[count++] = a;
		verts[count++] = b;
		verts[count++] = c;
	}

	void EmitRect(LPDIRECT3DDEVICE9 dev, float x, float y, float w, float h, unsigned col) {
		if (w <= 0.0f || h <= 0.0f) return;
		const CeCcQuadVertex v0 = {x,     y,     0.006f, 1.0f, col};
		const CeCcQuadVertex v1 = {x + w, y,     0.006f, 1.0f, col};
		const CeCcQuadVertex v2 = {x,     y + h, 0.006f, 1.0f, col};
		const CeCcQuadVertex v3 = {x + w, y + h, 0.006f, 1.0f, col};
		PushTri(dev, v0, v1, v2);
		PushTri(dev, v1, v3, v2);
	}

	void EmitNineSliceGlass(LPDIRECT3DDEVICE9 dev, const CeCarrierClashHudRect &rect,
	                        float radius, float inset, unsigned topCol, unsigned botCol) {
		const int kSegs = 8;
		const float rFill = (radius - inset > 1.0f) ? (radius - inset) : 1.0f;
		const float cx = rect.x + rect.w * 0.5f;
		const float cy = rect.y + rect.h * 0.5f;
		const float lx = rect.x + radius;
		const float ty = rect.y + radius;
		const float invH = rect.h > 1.0f ? (1.0f / rect.h) : 0.0f;

		float tlx[kSegs + 1], tly[kSegs + 1];
		for (int k = 0; k <= kSegs; ++k) {
			const float th = 3.14159265f + (1.57079633f * float(k) / float(kSegs));
			tlx[k] = lx + rFill * cosf(th);
			tly[k] = ty + rFill * sinf(th);
		}

		CeCcQuadVertex fan[1 + (kSegs + 1) * 4 + 1];
		int n = 0;
		fan[n++] = {cx, cy, 0.009f, 1.0f, LerpArgb(topCol, botCol, 0.5f)};
		auto emit = [&](float px, float py) {
			fan[n++] = {px, py, 0.009f, 1.0f, LerpArgb(topCol, botCol, (py - rect.y) * invH)};
		};
		for (int k = 0; k <= kSegs; ++k) emit(tlx[k], tly[k]);
		for (int k = kSegs; k >= 0; --k) emit(2.0f * cx - tlx[k], tly[k]);
		for (int k = 0; k <= kSegs; ++k) emit(2.0f * cx - tlx[k], 2.0f * cy - tly[k]);
		for (int k = kSegs; k >= 0; --k) emit(tlx[k], 2.0f * cy - tly[k]);
		fan[n++] = fan[1];

		for (int i = 1; i + 1 < n; ++i) {
			PushTri(dev, fan[0], fan[i], fan[i + 1]);
		}
	}

	void EmitNineSliceBracket(LPDIRECT3DDEVICE9 dev, const CeCarrierClashHudRect &rect,
	                          float radius, float glowPad, float strokeW,
	                          bool mirrorRight, float halfW, unsigned col) {
		const int kSegs = 8;
		const float cx = rect.x + rect.w * 0.5f;
		const float cy = rect.y + rect.h * 0.5f;
		const float lx = rect.x + radius;
		const float ty = rect.y + radius;
		const float coreHalf = strokeW * 0.5f;
		const float rMid = (radius - glowPad - coreHalf > 1.0f) ? (radius - glowPad - coreHalf) : 1.0f;
		const float bodySpan = (rect.w > 2.0f * radius) ? (rect.w - 2.0f * radius) : 0.0f;
		const float lipLen = (bodySpan * 0.14f < radius * 0.65f) ? (bodySpan * 0.14f) : (radius * 0.65f);

		struct SpinePt { float x, y, nx, ny, sw; };
		SpinePt pts[2 + (kSegs + 1) * 2];
		int ptCount = 0;
		if (lipLen > 1.0f) {
			pts[ptCount++] = {lx + lipLen, ty - rMid, 0.0f, -1.0f, 0.40f};
		}
		for (int k = kSegs; k >= 0; --k) {
			const float frac = float(k) / float(kSegs);
			const float th = 3.14159265f + (1.57079633f * frac);
			const float c = cosf(th), s = sinf(th);
			const float sw = 1.0f + 0.20f * sinf(frac * 3.14159265f);
			pts[ptCount++] = {lx + rMid * c, ty + rMid * s, c, s, sw};
		}
		for (int k = 0; k <= kSegs; ++k) {
			const float frac = float(k) / float(kSegs);
			const float th = 3.14159265f + (1.57079633f * frac);
			const float c = cosf(th), s = sinf(th);
			const float sw = 1.0f + 0.20f * sinf(frac * 3.14159265f);
			pts[ptCount++] = {lx + rMid * c, 2.0f * cy - (ty + rMid * s), c, -s, sw};
		}
		if (lipLen > 1.0f) {
			pts[ptCount++] = {lx + lipLen, 2.0f * cy - (ty - rMid), 0.0f, 1.0f, 0.40f};
		}

		CeCcQuadVertex strip[(2 + (kSegs + 1) * 2) * 2];
		const float minX = rect.x, maxX = rect.x + rect.w;
		const float minY = rect.y, maxY = rect.y + rect.h;
		auto clampPt = [&](float &px, float &py) {
			if (px < minX) px = minX;
			if (px > maxX) px = maxX;
			if (py < minY) py = minY;
			if (py > maxY) py = maxY;
		};
		for (int i = 0; i < ptCount; ++i) {
			float px = pts[i].x, py = pts[i].y;
			float nx = pts[i].nx, ny = pts[i].ny;
			if (mirrorRight) { px = 2.0f * cx - px; nx = -nx; }
			const float hw = halfW * pts[i].sw;
			float ox = px + nx * hw, oy = py + ny * hw;
			float ix = px - nx * hw, iy = py - ny * hw;
			clampPt(ox, oy);
			clampPt(ix, iy);
			strip[i * 2 + 0] = {ox, oy, 0.007f, 1.0f, col};
			strip[i * 2 + 1] = {ix, iy, 0.007f, 1.0f, col};
		}
		for (int i = 0; i + 1 < ptCount; ++i) {
			const CeCcQuadVertex &a0 = strip[i * 2 + 0];
			const CeCcQuadVertex &a1 = strip[i * 2 + 1];
			const CeCcQuadVertex &b0 = strip[(i + 1) * 2 + 0];
			const CeCcQuadVertex &b1 = strip[(i + 1) * 2 + 1];
			PushTri(dev, a0, a1, b0);
			PushTri(dev, a1, b1, b0);
		}
	}
};

CeCcHudBatch gHudBatch;

// Localized retail text.db IDs (english.dat):
//   534802956 (_231_LOSE_VENTURER): "The Venturer had to withdraw"
//   54406750  (GAME_OVER_DEATH):    "Battle Engine was destroyed."
constexpr int kVenturerLostTextId = 534802956;
constexpr int kBattleEngineLostTextId = 54406750;

// Opening title. Carrier Clash is an Onslaught CE original bonus duel, not a
// retail mission: the opening banner says so once, in place of the director's
// plain opening line. Every glyph is one FONT_SMALL has, and it is shorter than
// the longest banner this box already draws.
const char kOpeningTitle[] = "CARRIER CLASH (CE ORIGINAL) - BROADSIDE DUEL";

const char *BannerTextToDraw(const CeCarrierClashHudState &state) {
	if (state.phase == CE_CC_ACTIVE &&
	    std::strcmp(state.bannerText, CeCarrierClashActBanner(0)) == 0) {
		return kOpeningTitle;
	}
	return state.bannerText;
}

void DrawSafeHudTextScaled(CDXBitmapFont *font, float x, float y, unsigned colour,
                           const WCHAR *wide, float sx, float sy) {
	if (!font || !wide || !wide[0]) return;
	LT.SRS(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
	LT.SRS(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
	LT.SRS(D3DRS_ALPHABLENDENABLE, TRUE);
	LT.SRS(D3DRS_ALPHATESTENABLE, TRUE);
	LT.SRS(D3DRS_ZENABLE, FALSE);
	LT.SRS(D3DRS_ZWRITEENABLE, FALSE);
	font->DrawTextWithShadow(x, y, colour, const_cast<WCHAR *>(wide), 0, 0.0f, sx, sy);
}

void DrawSafeHudText(CDXBitmapFont *font, float x, float y, unsigned colour,
                     const char *ascii, float scale, float maxW) {
	if (!font || !ascii || !ascii[0]) return;
	WCHAR wide[80] = {};
	size_t n = 0u;
	for (; ascii[n] && n + 1u < 80u; ++n) {
		const char ch = CeCarrierClashIsFontSmallSafeChar(ascii[n]) ? ascii[n] : ' ';
		wide[n] = static_cast<WCHAR>(static_cast<unsigned char>(ch));
	}
	wide[n] = 0;
	SIZE ext = {0, 0};
	font->GetTextExtent(wide, &ext);
	float sx = scale;
	if (maxW > 8.0f && ext.cx > 0 && float(ext.cx) * sx > maxW) {
		sx = maxW / float(ext.cx);
		if (sx < scale * 0.55f) sx = scale * 0.55f;
	}
	DrawSafeHudTextScaled(font, x, y, colour, wide, sx, scale);
}

void DrawSafeHudTextCentered(CDXBitmapFont *font, float cx, float y, unsigned colour,
                             const char *ascii, float scale, float maxW) {
	if (!font || !ascii || !ascii[0]) return;
	WCHAR wide[80] = {};
	size_t n = 0u;
	for (; ascii[n] && n + 1u < 80u; ++n) {
		const char ch = CeCarrierClashIsFontSmallSafeChar(ascii[n]) ? ascii[n] : ' ';
		wide[n] = static_cast<WCHAR>(static_cast<unsigned char>(ch));
	}
	wide[n] = 0;
	SIZE ext = {0, 0};
	font->GetTextExtent(wide, &ext);
	float sx = scale;
	if (maxW > 8.0f && ext.cx > 0 && float(ext.cx) * sx > maxW) {
		sx = maxW / float(ext.cx);
		if (sx < scale * 0.55f) sx = scale * 0.55f;
	}
	const float drawW = float(ext.cx) * sx;
	DrawSafeHudTextScaled(font, floorf(cx - drawW * 0.5f), y, colour, wide, sx, scale);
}

void DrawSafeHudTextRight(CDXBitmapFont *font, float rightX, float y, unsigned colour,
                          const char *ascii, float scale, float maxW) {
	if (!font || !ascii || !ascii[0]) return;
	WCHAR wide[80] = {};
	size_t n = 0u;
	for (; ascii[n] && n + 1u < 80u; ++n) {
		const char ch = CeCarrierClashIsFontSmallSafeChar(ascii[n]) ? ascii[n] : ' ';
		wide[n] = static_cast<WCHAR>(static_cast<unsigned char>(ch));
	}
	wide[n] = 0;
	SIZE ext = {0, 0};
	font->GetTextExtent(wide, &ext);
	float sx = scale;
	if (maxW > 8.0f && ext.cx > 0 && float(ext.cx) * sx > maxW) {
		sx = maxW / float(ext.cx);
		if (sx < scale * 0.55f) sx = scale * 0.55f;
	}
	const float drawW = float(ext.cx) * sx;
	DrawSafeHudTextScaled(font, floorf(rightX - drawW), y, colour, wide, sx, scale);
}

// The live half of the separation guard (the director re-issues lane orders on
// its own): two capital hulls closer than kCeCcHardSeparationDist are eased
// apart along the line between them, a fraction of a metre a tick, and lose the
// part of their velocity that was closing the gap. Sim phase only.
void EnforceFlagshipSeparation(CUnit *venturer, CUnit *fenrir) {
	if (!venturer || !fenrir) return;
	const FVector vp = venturer->GetPos();
	const FVector fp = fenrir->GetPos();
	const float kMaxStepPerTick = 0.60f;
	const CeCarrierClashSeparationPush push = CeCarrierClashComputeSeparationPush(
		vp.X, vp.Y, fp.X, fp.Y, kCeCcHardSeparationDist, kMaxStepPerTick);
	if (!push.push) return;
	float nx = fp.X - vp.X, ny = fp.Y - vp.Y;
	const float d = std::sqrt(nx * nx + ny * ny);
	if (d > 1e-3f) { nx /= d; ny /= d; } else { nx = 1.0f; ny = 0.0f; }

	venturer->MoveTo(FVector(vp.X + push.venturerDx, vp.Y + push.venturerDy, vp.Z));
	fenrir->MoveTo(FVector(fp.X + push.fenrirDx, fp.Y + push.fenrirDy, fp.Z));

	FVector vv = venturer->GetVelocity();
	const float vClosing = vv.X * nx + vv.Y * ny;       // > 0: Venturer heading at Fenrir
	if (vClosing > 0.0f) {
		vv.X -= vClosing * nx;
		vv.Y -= vClosing * ny;
		venturer->SetVelocity(vv);
	}
	FVector fv = fenrir->GetVelocity();
	const float fClosing = -(fv.X * nx + fv.Y * ny);    // > 0: Fenrir heading at the Venturer
	if (fClosing > 0.0f) {
		fv.X += fClosing * nx;
		fv.Y += fClosing * ny;
		fenrir->SetVelocity(fv);
	}
}

// Leaves the device the way HUD.RenderObjectiveBar leaves it for the hooks and
// engine passes that draw after this one: back-face culling, alpha test and
// straight alpha blending on, fog and lighting as the HUD pass has them (off),
// depth test on, stage 0 at the engine's own texture * diffuse modulate.
void RestoreHudDeviceState() {
	LT.SRS(D3DRS_CULLMODE, D3DCULL_CCW);
	LT.SRS(D3DRS_ALPHATESTENABLE, TRUE);
	LT.SRS(D3DRS_ALPHABLENDENABLE, TRUE);
	LT.SRS(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
	LT.SRS(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
	LT.SRS(D3DRS_FOGENABLE, FALSE);
	LT.SRS(D3DRS_LIGHTING, FALSE);
	LT.SRS(D3DRS_ZENABLE, TRUE);
	LT.SRS(D3DRS_ZWRITEENABLE, TRUE);
	LT.SRS(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
	LT.STS(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
	LT.STS(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
	LT.SetModulate(0);
	LT.STS(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
	LT.STS(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
	LT.STS(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
	LT.STS(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
	LT.STS(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
}

} // namespace

extern "C" void PortCeCarrierClashSetMessage(const char *message) {
	SetRefusal(message);
}

extern "C" bool PortCeCarrierClashBegin(void) {
	gLoadRefused = false;
	gPendingNotice = false;
	gNotice = NULL;
	if (!CanBeginSession()) {
		SetRefusal("Close other special modes before starting Carrier Clash.");
		PortSessionLog(PORT_SESSION_GAME, false, "carrier clash refused: another mode or fence active");
		return false;
	}
	if (CeModeBegin(CE_MODE_CARRIER_CLASH) != CE_MODE_BEGUN) {
		SetRefusal("Close other special modes before starting Carrier Clash.");
		PortSessionLog(PORT_SESSION_GAME, false, "carrier clash refused: mode conflict");
		return false;
	}
	if (!PortCeCarrierClashPreflightAndBuildWorld()) {
		CeModeEnd(CE_MODE_CARRIER_CLASH);
		return false;
	}
	CaptureCareerSnapshot();
	CeCareerSnapshotAcquire(CE_MODE_CARRIER_CLASH, gCareerSnapshot, sizeof(CCareer));
	gArmed = true;
	gP0StasisApplied = false;
	gOutcomeShieldApplied = false;
	gDirector.Arm();
	return true;
}

extern "C" bool PortCeCarrierClashActive(void) {
	return gArmed && PortCeLayer() && PortCeMenus() && !GAME.IsMultiplayer();
}

extern "C" void PortCeCarrierClashCancel(void) {
	gPhysicsRestore.Restore();
	ResetMarshallTracking();
	gArmed = false;
	gLoadRefused = false;
	gP0StasisApplied = false;
	gOutcomeShieldApplied = false;
	ClearCareerSnapshot();
	CeModeEnd(CE_MODE_CARRIER_CLASH);
	gDirector.Reset();
	PortCeCarrierClashDropWorld();
}

extern "C" const char *PortCeCarrierClashMessage(void) {
	return gMessage;
}

extern "C" bool PortCeCarrierClashLoadRefused(void) {
	if (!gArmed) return false;
	gLoadRefused = true;
	gNotice = gMessage;
	gPendingNotice = true;
	PortSessionLog(PORT_SESSION_GAME, true, "carrier clash load refused cleanly: %s", gMessage);
	return true;
}

extern "C" bool PortCeCarrierClashTakeReturn(void) {
	if (!gArmed) return false;
	const bool hadNotice = gLoadRefused && gNotice != NULL;
	const char *savedNotice = gNotice;
	PortCeCarrierClashCancel();
	if (hadNotice) {
		gNotice = savedNotice;
		gPendingNotice = true;
	}
	return true;
}

extern "C" bool PortCeCarrierClashTakeNotice(const char **sentence) {
	if (sentence) *sentence = NULL;
	if (!gPendingNotice) return false;
	gPendingNotice = false;
	if (sentence) *sentence = gNotice;
	gNotice = NULL;
	return true;
}

extern "C" void PortCeCarrierClashLevelBegin(int level) {
	if (!PortCeCarrierClashActive() || level != CeCarrierClashWorld::kArchiveLevel)
		return;
	gP0StasisApplied = false;
	gOutcomeShieldApplied = false;
	ResetMarshallTracking();
	gPhysicsRestore.Apply();
	gDirector.BeginLevel();

	// Configure flagships and escort cruisers before binding telemetry so
	// GetMaxLife() / GetLife() already reflect Carrier Clash tuning.
	CeEntityWorldLookupScope worldLookupScope;
	ListIterator<CUnit> it(&WORLD.GetUnitNB());
	for (CUnit *u = it.First(); u; u = it.Next()) {
		if (!u || u->IsA(THING_TYPE_COMPONENT) || !u->GetUnitData() || !u->GetUnitData()->mName) continue;
		const CeEntityHandle h = CeEntityHandleFor(u);
		if (h == kCeEntityHandleInvalid) continue;
		const char *defName = u->GetUnitData()->mName;
		if (CeCarrierClashWorld::StrEqualsIgnoreCase(defName, CeCarrierClashWorld::kVenturerUnit) &&
		    static_cast<int>(u->GetAllegiance()) == CeCarrierClashWorld::kAllegianceForseti) {
			ConfigureVenturerForClash(u);
		} else if ((CeCarrierClashWorld::StrEqualsIgnoreCase(defName, CeCarrierClashWorld::kFenrirUnit) ||
		            CeCarrierClashWorld::StrEqualsIgnoreCase(defName, CeCarrierClashWorld::kFenrirAltUnit)) &&
		           static_cast<int>(u->GetAllegiance()) == CeCarrierClashWorld::kAllegianceMuspell) {
			ConfigureFenrirForClash(u);
		} else if (CeCarrierClashWorld::StrEqualsIgnoreCase(defName, CeCarrierClashWorld::kEscortCruiserUnit) &&
		           static_cast<int>(u->GetAllegiance()) == CeCarrierClashWorld::kAllegianceForseti) {
			ConfigureMarshallForClash(u, h);
		}
		gDirector.OnUnitSpawn(h, defName, static_cast<int>(u->GetAllegiance()),
		                      u->GetLife(), u->GetMaxLife());
	}
	PortSessionLog(PORT_SESSION_GAME, false,
	               "carrier clash started: venturer=0x%08x fenrir=0x%08x",
	               static_cast<unsigned>(gDirector.VenturerHandle()),
	               static_cast<unsigned>(gDirector.FenrirHandle()));
}

extern "C" void PortCeCarrierClashLevelEnd(int level, int quit) {
	(void)level;
	gPhysicsRestore.Restore();
	ResetMarshallTracking();
	if (!gArmed) return;
	gP0StasisApplied = false;
	gOutcomeShieldApplied = false;
	const bool keepForRetry = (quit == QT_RESTART_LEVEL) && !gLoadRefused;
	gDirector.EndLevel(keepForRetry);
	if (keepForRetry) {
		PortCeCarrierClashMarkRetryReset();
	}
}

extern "C" void PortCeCarrierClashUnitSpawn(CUnit *unit, CInitThing *init) {
	(void)init;
	if (!PortCeCarrierClashActive() || !gDirector.IsRunning() || !unit) return;
	if (unit->IsA(THING_TYPE_COMPONENT)) return;
	CUnitData *data = unit->GetUnitData();
	if (!data || !data->mName) return;
	const CeEntityHandle h = CeEntityHandleFor(unit);
	if (h == kCeEntityHandleInvalid) return;
	gDirector.OnUnitSpawn(h, data->mName, static_cast<int>(unit->GetAllegiance()),
	                      unit->GetLife(), unit->GetMaxLife());
}

extern "C" void PortCeCarrierClashUnitDestroyed(CUnit *unit) {
	if (!PortCeCarrierClashActive() || !gDirector.IsRunning() || !unit) return;
	if (unit->IsA(THING_TYPE_COMPONENT)) {
		ApplyFenrirComponentBonusDamage(unit);
		return;
	}
	const CeEntityHandle h = CeEntityHandleLookup(unit);
	if (h != kCeEntityHandleInvalid) {
		gDirector.OnUnitDestroyed(h);
	}
	if (unit->IsA(THING_TYPE_BATTLE_ENGINE)) {
		const bool drivingOther = gP0StasisApplied || IsP0DrivingOtherUnit();
		CPlayer *p0 = GAME.GetPlayer(0);
		if (!drivingOther && p0 && p0->GetBattleEngine() == unit) {
			gDirector.OnPlayerLost();
		}
	}
}

extern "C" int PortCeCarrierClashBeInStasis(const void *be) {
	if (!PortCeCarrierClashActive() || !gDirector.IsRunning() || !be) return 0;
	CPlayer *p0 = GAME.GetPlayer(0);
	if (!p0 || static_cast<const void *>(p0->GetBattleEngine()) != be) return 0;
	if (gOutcomeShieldApplied || gDirector.Phase() == CE_CC_VICTORY ||
	    (gDirector.Phase() == CE_CC_DEFEAT && !gDirector.OutcomeDeclared()))
		return 1;
	return (gP0StasisApplied || IsP0DrivingOtherUnit()) ? 1 : 0;
}

extern "C" void PortCeCarrierClashTickPre(void) {
	if (!PortCeCarrierClashActive() || !gDirector.IsRunning()) return;
	// Direct P0 death runs GAME.DeclarePlayerDead() before ce_hook_unit_destroyed; keep director synced.
	if (GAME.GetGameState() == GAME_STATE_LEVEL_LOST && gDirector.Phase() == CE_CC_ACTIVE) {
		gDirector.OnPlayerLost();
		gDirector.MarkOutcomeDeclared();
	}
	if (GAME.IsPaused() || GAME.GetGameState() == GAME_STATE_PRE_RUNNING) return;

	UpdateP0PlayUnitStasis();

	CUnit *venturer = CeEntityHandleResolveUnit(gDirector.VenturerHandle());
	CUnit *fenrir = CeEntityHandleResolveUnit(gDirector.FenrirHandle());
	const bool venturerAlive = venturer && !venturer->IsDying() && !venturer->IsShuttingDown() && venturer->GetLife() > 0.0f;
	const bool fenrirAlive = fenrir && !fenrir->IsDying() && !fenrir->IsShuttingDown() && fenrir->GetLife() > 0.0f;

	gDirector.UpdateFlagshipTelemetry(
		venturerAlive ? venturer->GetLife() : 0.0f,
		venturer ? venturer->GetMaxLife() : 0.0f,
		venturerAlive,
		fenrirAlive ? fenrir->GetLife() : 0.0f,
		fenrir ? fenrir->GetMaxLife() : 0.0f,
		fenrirAlive);

	if (venturerAlive && fenrirAlive) {
		const FVector vp = venturer->GetPos();
		const FVector fp = fenrir->GetPos();
		gDirector.UpdateFlagshipPositions(vp.X, vp.Y, fp.X, fp.Y);
	} else {
		gDirector.ClearFlagshipPositions();
	}

	if (gDirector.Phase() == CE_CC_ACTIVE) {
		if (gEventBannerTimer > 0.0f) {
			gEventBannerTimer -= CLOCK_TICK;
			if (gEventBannerTimer <= 0.0f) {
				gEventBannerTimer = 0.0f;
				gEventBannerText[0] = '\0';
			}
		}
		if (fenrirAlive) {
			UnlockFenrirMainGunIfNeeded(fenrir);
		}
		UpdateMarshallEscortPatrols(CLOCK_TICK);

		int liveUnits = 0;
		ListIterator<CUnit> it(&WORLD.GetUnitNB());
		for (CUnit *u = it.First(); u; u = it.Next()) {
			if (u && !u->IsA(THING_TYPE_COMPONENT) && !u->IsDying() && !u->IsShuttingDown()) ++liveUnits;
		}

		CeCarrierClashSpawnOrder spawns[4] = {};
		int spawnCount = 0;
		CeCarrierClashPatrolOrder vPatrol = {}, fPatrol = {};
		gDirector.Tick(CLOCK_TICK, liveUnits, spawns, 4, &spawnCount, &vPatrol, &fPatrol);

		if (vPatrol.valid && venturerAlive) {
			venturer->GoToPoint(FVector(vPatrol.x, vPatrol.y, vPatrol.z), FALSE);
		}
		if (fPatrol.valid && fenrirAlive) {
			fenrir->GoToPoint(FVector(fPatrol.x, fPatrol.y, fPatrol.z), FALSE);
		}
		if (venturerAlive && fenrirAlive) {
			EnforceFlagshipSeparation(venturer, fenrir);
		}
		for (int i = 0; i < spawnCount; ++i) {
			SpawnDynamicEscort(spawns[i]);
		}
	}

	// The director's phase turns the instant a flagship falls; the level result
	// waits a few seconds so the death plays out in the world instead of freezing
	// on its first frame. The player cannot lose the level during that hold.
	if (!gDirector.OutcomeDeclared() && GAME.GetGameState() == GAME_STATE_PLAYING &&
	    (gDirector.Phase() == CE_CC_VICTORY || gDirector.Phase() == CE_CC_DEFEAT)) {
		if (!gOutcomeShieldApplied && !gP0StasisApplied) {
			CPlayer *p0 = GAME.GetPlayer(0);
			CBattleEngine *be = p0 ? p0->GetBattleEngine() : NULL;
			if (be) {
				be->SetVulnerable(FALSE);
				gOutcomeShieldApplied = true;
			}
		}
		if (gDirector.TickOutcomeHold(CLOCK_TICK)) {
			gDirector.MarkOutcomeDeclared();
			if (gDirector.Phase() == CE_CC_VICTORY) {
				GAME.DeclareLevelWon();
			} else {
				const int reasonId = venturerAlive ? kBattleEngineLostTextId : kVenturerLostTextId;
				GAME.DeclareLevelLost(reasonId, FALSE);
			}
		}
	}
}

namespace {

bool ShouldRenderCarrierClashHud(bool overlayPass, bool *outEndState) {
	if (outEndState) *outEndState = false;
	if (!PortCeCarrierClashActive() || !gDirector.IsRunning()) return false;
	const EGameState gs = GAME.GetGameState();
	const bool endState = (gs == GAME_STATE_LEVEL_WON || gs == GAME_STATE_LEVEL_LOST);
	if (outEndState) *outEndState = endState;
	const bool pauseMenuOpen = (GAME.GetPauseMenu() && GAME.GetPauseMenu()->mActive);
	if (PortCePhotoOn() || GAMEINTERFACE.IsMenuUp() || pauseMenuOpen) return false;
	if (PortCeCmdMapOpen && PortCeCmdMapOpen()) return false;
	if (GAME.GetGameState() != GAME_STATE_PLAYING && !endState) return false;
	if (!endState && GAME.IsPaused()) return false;
	if (overlayPass && !endState) return false;
	return true;
}

void RenderCarrierClashHud(bool overlayPass) {
	bool endState = false;
	if (!ShouldRenderCarrierClashHud(overlayPass, &endState)) return;
	// The end-of-level darkener is drawn after the HUD pass: an outcome drawn there
	// sits under it. The overlay pass draws the outcome instead, above the darkener.
	if (endState != overlayPass) return;

	LPDIRECT3DDEVICE9 dev = LT.GetDevice();
	CDXBitmapFont *font = PLATFORM.Font(FONT_SMALL);
	if (!dev || !font) return;

	const float vw = static_cast<float>(PLATFORM.GetWindowWidth());
	const float vh = static_cast<float>(PLATFORM.GetWindowHeight());
	if (!(vw > 0.0f && vh > 0.0f)) return;
	const float uiScale = ComputeCarrierClashUiScale(vh);

	const CeCarrierClashHudState state = gDirector.BuildHudState();
	const bool outcome = (state.phase == CE_CC_VICTORY || state.phase == CE_CC_DEFEAT);
	const bool showEventBanner = !state.showBanner && !outcome && gEventBannerTimer > 0.0f && gEventBannerText[0] != '\0';
	const bool showAnyBanner = state.showBanner || showEventBanner;
	const CeCarrierClashHudLayout layout = CeCarrierClashComputeHudLayout(vw, vh, uiScale, showAnyBanner);
	if (!layout.valid) return;

	BeginHudUntextured();
	gHudBatch.Reset();

	// 9-slice top-center tactical strip: dark maritime glass + Forseti cyan left
	// bracket + Muspell crimson right bracket + dual flagship hull bars.
	const float inset = layout.glowPad + layout.strokeWidth * 0.45f;
	gHudBatch.EmitNineSliceGlass(dev, layout.panel, layout.cornerRadius, inset, 0xd80b1c2eu, 0xe406101au);

	const float coreHalf = layout.strokeWidth * 0.5f;
	// Left bracket (Forseti cyan)
	gHudBatch.EmitNineSliceBracket(dev, layout.panel, layout.cornerRadius, layout.glowPad, layout.strokeWidth,
	                               false, coreHalf + layout.glowPad, 0x4c28d4ffu);
	gHudBatch.EmitNineSliceBracket(dev, layout.panel, layout.cornerRadius, layout.glowPad, layout.strokeWidth,
	                               false, coreHalf, 0xf23ce4ffu);
	gHudBatch.EmitNineSliceBracket(dev, layout.panel, layout.cornerRadius, layout.glowPad, layout.strokeWidth,
	                               false, coreHalf * 0.42f, 0xffccf8ffu);
	// Right bracket (Muspell crimson)
	gHudBatch.EmitNineSliceBracket(dev, layout.panel, layout.cornerRadius, layout.glowPad, layout.strokeWidth,
	                               true, coreHalf + layout.glowPad, 0x4cff4414u);
	gHudBatch.EmitNineSliceBracket(dev, layout.panel, layout.cornerRadius, layout.glowPad, layout.strokeWidth,
	                               true, coreHalf, 0xf2f04e1au);
	gHudBatch.EmitNineSliceBracket(dev, layout.panel, layout.cornerRadius, layout.glowPad, layout.strokeWidth,
	                               true, coreHalf * 0.42f, 0xffffc464u);

	// Hull bar tracks and proportional fills
	gHudBatch.EmitRect(dev, layout.venturerBar.x, layout.venturerBar.y, layout.venturerBar.w, layout.venturerBar.h, 0xc0081622u);
	gHudBatch.EmitRect(dev, layout.fenrirBar.x, layout.fenrirBar.y, layout.fenrirBar.w, layout.fenrirBar.h, 0xc0220a08u);

	const float vFrac = static_cast<float>(state.venturerPct) * 0.01f;
	const float fFrac = static_cast<float>(state.fenrirPct) * 0.01f;
	// Below 35% a hull bar turns amber and breathes; crossing 75 / 50 / 25 flashes
	// the whole bar white for under a second so the act change reads at a glance.
	const float vPulse = CeCarrierClashLowHullPulse(state.venturerPct, state.elapsedSec);
	const float fPulse = CeCarrierClashLowHullPulse(state.fenrirPct, state.elapsedSec);
	unsigned vFillCol = state.venturerPct >= kCeCcLowHullPct
		? 0xf032d8ffu : LerpArgb(0xf0c87a18u, 0xf0ffd070u, vPulse);
	unsigned fFillCol = state.fenrirPct >= kCeCcLowHullPct
		? 0xf0ff4c28u : LerpArgb(0xf0c85a20u, 0xf0ffc060u, fPulse);
	vFillCol = LerpArgb(vFillCol, 0xffffffffu, state.venturerFlash);
	fFillCol = LerpArgb(fFillCol, 0xffffffffu, state.fenrirFlash);
	if (state.venturerFlash > 0.0f) {
		const float pad = floorf(2.0f * uiScale);
		gHudBatch.EmitRect(dev, layout.venturerBar.x - pad, layout.venturerBar.y - pad,
		                   layout.venturerBar.w + 2.0f * pad, layout.venturerBar.h + 2.0f * pad,
		                   LerpArgb(0x0032d8ffu, 0x9032d8ffu, state.venturerFlash));
	}
	if (state.fenrirFlash > 0.0f) {
		const float pad = floorf(2.0f * uiScale);
		gHudBatch.EmitRect(dev, layout.fenrirBar.x - pad, layout.fenrirBar.y - pad,
		                   layout.fenrirBar.w + 2.0f * pad, layout.fenrirBar.h + 2.0f * pad,
		                   LerpArgb(0x00ff4c28u, 0x90ff4c28u, state.fenrirFlash));
	}
	gHudBatch.EmitRect(dev, layout.venturerBar.x + 1.0f, layout.venturerBar.y + 1.0f,
	                   (layout.venturerBar.w - 2.0f) * vFrac, layout.venturerBar.h - 2.0f, vFillCol);
	// Fenrir bar drains inward toward centre for clean mirrored contrast
	const float fFillW = (layout.fenrirBar.w - 2.0f) * fFrac;
	gHudBatch.EmitRect(dev, layout.fenrirBar.x + layout.fenrirBar.w - 1.0f - fFillW,
	                   layout.fenrirBar.y + 1.0f, fFillW, layout.fenrirBar.h - 2.0f, fFillCol);

	// Mirrored threshold tick marks at 75 / 50 / 25 on both flagship hull bars:
	// Venturer dims crossed damage thresholds; Fenrir lights reached battle acts.
	for (int k = 1; k <= kCeCcActCount; ++k) {
		const float frac = 1.0f - 0.25f * float(k);
		const float tw = uiScale >= 1.5f ? 2.0f : 1.0f;
		const float vx = layout.venturerBar.x + 1.0f + (layout.venturerBar.w - 2.0f) * frac;
		const int threshPct = 100 - 25 * k;
		gHudBatch.EmitRect(dev, floorf(vx), layout.venturerBar.y - floorf(2.0f * uiScale), tw,
		                   layout.venturerBar.h + floorf(4.0f * uiScale),
		                   state.venturerPct <= threshPct ? 0xff9cecffu : 0x78cceeffu);
		const float tx = layout.fenrirBar.x + layout.fenrirBar.w - 1.0f - (layout.fenrirBar.w - 2.0f) * frac;
		gHudBatch.EmitRect(dev, floorf(tx), layout.fenrirBar.y - floorf(2.0f * uiScale), tw,
		                   layout.fenrirBar.h + floorf(4.0f * uiScale),
		                   state.battleAct >= k ? 0xffffe0a0u : 0x90ffffffu);
	}

	// 9-slice banner below the status strip: the outcome (Forseti cyan for a win,
	// Muspell crimson for a loss) or, during the battle, the act that just began (amber).
	if (layout.showBanner) {
		const bool won = (state.phase == CE_CC_VICTORY);
		const unsigned topGlass = !outcome ? 0xe0241a0au : won ? 0xe00b2638u : 0xe02c0e0cu;
		const unsigned botGlass = !outcome ? 0xe8120c04u : won ? 0xe8061420u : 0xe8180606u;
		const unsigned haloCol = !outcome ? 0x50ffb028u : won ? 0x5028e0ffu : 0x50ff3c20u;
		const unsigned bodyCol = !outcome ? 0xf4ffc040u : won ? 0xf43ce4ffu : 0xf4f04e1au;
		const unsigned coreCol = !outcome ? 0xfffff0c8u : won ? 0xffd8fbffu : 0xffffc870u;
		const float br = floorf(10.0f * uiScale);
		gHudBatch.EmitNineSliceGlass(dev, layout.bannerBox, br, inset, topGlass, botGlass);
		for (int side = 0; side < 2; ++side) {
			const bool right = (side == 1);
			gHudBatch.EmitNineSliceBracket(dev, layout.bannerBox, br, layout.glowPad, layout.strokeWidth, right, coreHalf + layout.glowPad, haloCol);
			gHudBatch.EmitNineSliceBracket(dev, layout.bannerBox, br, layout.glowPad, layout.strokeWidth, right, coreHalf, bodyCol);
			gHudBatch.EmitNineSliceBracket(dev, layout.bannerBox, br, layout.glowPad, layout.strokeWidth, right, coreHalf * 0.42f, coreCol);
		}
	}

	gHudBatch.Flush(dev);
	EndHudUntextured();

	// Crisp FONT_SMALL labels (strictly safe glyphs)
	const float textScale = 0.85f * uiScale;
	const float textY = layout.panel.y + floorf(6.0f * uiScale);
	DrawSafeHudText(font, layout.venturerBar.x, textY, 0xffcceeffu,
	                state.venturerText, textScale, layout.venturerBar.w);
	DrawSafeHudTextCentered(font, layout.panel.x + layout.panel.w * 0.5f, textY, 0xffe8eef4u,
	                        "VS", textScale * 0.90f, floorf(28.0f * uiScale));
	DrawSafeHudTextRight(font, layout.fenrirBar.x + layout.fenrirBar.w, textY, 0xffffd4c0u,
	                     state.fenrirText, textScale, layout.fenrirBar.w);

	if (layout.showBanner) {
		const unsigned bannerCol = !outcome ? 0xffffe2a0u
		                         : (state.phase == CE_CC_VICTORY) ? 0xff7cf4ffu : 0xffff8860u;
		const float bannerY = layout.bannerBox.y + floorf(7.0f * uiScale);
		const char *bannerLine = showEventBanner ? gEventBannerText : BannerTextToDraw(state);
		DrawSafeHudTextCentered(font, layout.bannerBox.x + layout.bannerBox.w * 0.5f, bannerY,
		                        bannerCol, bannerLine, 0.95f * uiScale,
		                        layout.bannerBox.w - floorf(24.0f * uiScale));
	}

	// Every state this pass changed goes back, text included, so the hooks and
	// engine passes after it see the device the HUD pass handed over.
	RestoreHudDeviceState();
}

} // namespace

extern "C" float PortCeCarrierClashHudTopBottom(float viewportW, float viewportH) {
	if (!(viewportW > 0.0f && viewportH > 0.0f)) return 0.0f;
	if (!ShouldRenderCarrierClashHud(false, NULL)) return 0.0f;
	const float uiScale = ComputeCarrierClashUiScale(viewportH);
	const CeCarrierClashHudState state = gDirector.BuildHudState();
	const bool showAnyBanner = state.showBanner || (gEventBannerTimer > 0.0f && gEventBannerText[0] != '\0');
	const CeCarrierClashHudLayout layout = CeCarrierClashComputeHudLayout(viewportW, viewportH, uiScale, showAnyBanner);
	if (!layout.valid) return 0.0f;
	return layout.showBanner ? (layout.bannerBox.y + layout.bannerBox.h)
	                         : (layout.panel.y + layout.panel.h);
}

extern "C" void PortCeCarrierClashDrawHud(CPlayer *player, int viewpoint) {
	(void)player;
	if (viewpoint != 0) return;
	RenderCarrierClashHud(false);
}

// The Victory / Defeat strip and banner: drawn here, after the end-of-level
// darkener, so the outcome reads at full brightness over the dimmed world.
extern "C" void PortCeCarrierClashDrawOverlay(void) {
	RenderCarrierClashHud(true);
}

extern "C" void PortCeCarrierClashFilterSave(CCareer *career, void *dest) {
	if (career != &CAREER || !dest || !gCareerSnapshotHeld || !gArmed) return;
	CCareer filtered;
	std::memcpy((void *)&filtered, (const void *)gCareerSnapshot, sizeof(filtered));
	filtered.SetMusicVolume(career->GetMusicVolume());
	filtered.SetSoundVolume(career->GetSoundVolume());
	for (int player = 0; player < 2; ++player) {
		filtered.SetInvertYAxis(player, career->GetInvertYAxis(player));
		filtered.SetInvertJetYAxis(player, career->GetInvertJetYAxis(player));
		filtered.SetIsGod(player, career->GetIsGod(player));
		filtered.SetVibration(player, career->GetVibration(player));
		filtered.SetControllerConfigurationNum(player, career->GetControllerConfigurationNum(player));
	}
	filtered.SetScreenPosX(career->GetScreenPosX());
	filtered.SetScreenPosY(career->GetScreenPosY());
	std::memcpy(dest, (const void *)&filtered, sizeof(filtered));
}

#endif
