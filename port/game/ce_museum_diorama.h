// SPDX-License-Identifier: GPL-3.0-only
// port/game/ce_museum_diorama.h: Four glass-domed living tabletop battle dioramas staged
// symmetrically in the Grand Atrium. Pure C++14 specification, terrain relief math,
// slope-conforming miniature unit kinematics, choreographed 3D combat tracer trajectories,
// interactive brass pause/resume lectern stud picking, and curator plaque focus - host-tested
// under ASan/UBSan by port/tools/ce_museum_diorama_tests.py.
#ifndef CE_MUSEUM_DIORAMA_H
#define CE_MUSEUM_DIORAMA_H

#include "ce_museum_tour.h"
#include <cmath>
#include <cstdint>

namespace CeMuseumDiorama {

enum {
    kDioramaCount = 4,
    kMaxUnitsPerDiorama = 18,
    kMaxTracersPerDiorama = 16
};

constexpr float kPi = 3.14159265359f;
constexpr float kTableRadius = 2.05f;
constexpr float kTerrainRadius = 1.84f;
constexpr float kDomeRadius = 1.94f;
constexpr float kTabletopZ = 1.05f;
constexpr float kDomeTopZ = 3.05f;
constexpr float kStudRadius = 0.16f;
constexpr float kStudMaxRange = 5.5f;
constexpr float kFocusMaxRange = 9.5f;

// Shared curator lectern geometry constants so StudPosition, static lectern mesh, and
// rendered bevelled status jewel agree to sub-millimetre precision.
constexpr float kLecternTiltRad = 0.56f;
constexpr float kLecternDeskH = 0.998f;
constexpr float kLecternJewelDu = 0.044f;
constexpr float kLecternJewelDf = -0.02759f;

// Forward fire-cone half-angle cosines: rigid-hull shooters (cos 42 deg) and turrets (cos 18 deg).
constexpr float kRigidFireConeCos = 0.7431448f;
constexpr float kTurretFireConeCos = 0.9510565f;
// Orbiting aircraft vertical bob amplitude (metres).
constexpr float kOrbitBobAmp = 0.018f;

enum Theme {
    kThemeCoastal = 0,
    kThemeVolcanic = 1,
    kThemeSkycarrier = 2,
    kThemeNautilus = 3
};

enum MotionKind {
    kMotionStatic = 0,
    kMotionPatrol = 1,
    kMotionOrbit = 2,
    kMotionHoverShip = 3,
    kMotionTurretSweep = 4
};

enum FallbackShape {
    kShapeTank = 0,
    kShapeJet = 1,
    kShapeShip = 2,
    kShapeWalker = 3,
    kShapeFortress = 4,
    kShapeSubmarine = 5
};

enum TracerStyle {
    kTracerPulse = 0,
    kTracerBeam = 1,
    kTracerArtillery = 2,
    kTracerFlak = 3
};

// Engine retail yaw convention (matching FMatrix::MakeRotationF transpose where local +Y is nose,
// +X is starboard, -Z is up):
//   yaw = 0 -> +Y North, yaw = -pi/2 -> +X East, yaw = +pi/2 -> -X West, yaw = pi -> -Y South.
inline float HeadingToRetailYaw(float fx, float fy) {
    return std::atan2(-fx, fy);
}

inline float Clamp01F(float v) {
    return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
}

inline float SmoothStepF(float e0, float e1, float x) {
    const float t = Clamp01F((x - e0) / (e1 - e0));
    return t * t * (3.0f - 2.0f * t);
}

struct UnitSpec {
    const char *meshStem;   // retail data/resources/meshes/m_<stem>.msh.aya stem
    bool isForseti;
    FallbackShape fallback;
    MotionKind motion;
    float baseX, baseY;     // relative to table centre (metres)
    float baseZ;            // seating offset above terrain/water (surface) or altitude above tabletop (airborne)
    float moveAmp;          // orbit radius (m), patrol lunge (m), hover sway (m), or turret sweep (rad)
    float speedRad;         // angular / cycle speed (rad/s)
    float headingRad;       // explicit retail yaw (rad; overridden by aimUnit bearing when aimUnit >= 0)
    float phaseRad;         // animation phase ONLY (rad)
    float bankRad;          // roll bank magnitude for orbiting aircraft (rad)
    float targetSpan;       // miniature visual diameter (metres, tiered scale hierarchy)
    int aimUnit;            // target unit index for turrets/emplacements/patrols (-1 = use headingRad)
    bool waterlineAnchor;   // true: anchor retail Z=0 waterline at water surface instead of maxZ keel
    bool isAirborne;        // true: altitude relative to tabletop and center-of-mass rotation pivot
    float heightFrac;       // fractional muzzle/impact height along miniature vertical height
    float meshYawOffsetRad; // corrective mesh-local yaw (e.g. kPi for -Y-authored ft_pulse)
    uint32_t restFrame;     // retail mesh animation frame (e.g. 14u for deployed Muspell turrets)
};

struct TracerSpec {
    unsigned fromUnit;
    unsigned toUnit;
    uint32_t colour;        // 0xAARRGGBB luminous bolt colour
    float arcHeight;        // 0 for laser/pulse, >0 for curved artillery/mortar/torpedo arc
    float periodSec;        // fire cycle period
    float phaseSec;         // staggered firing phase
    TracerStyle style;      // pulse salvo, sustained beam, artillery arc, or AA flak
};

struct DioramaSpec {
    Theme theme;
    const char *title;
    const char *subtitle;
    const char *caption;
    float localX, localY;   // Atrium centre in visitor-local metres
    float studDirX, studDirY;
    unsigned unitCount;
    UnitSpec units[kMaxUnitsPerDiorama];
    unsigned tracerCount;
    TracerSpec tracers[kMaxTracersPerDiorama];
};

// Four symmetrically placed circular command tables in the 4 open quadrants of the Grand Atrium,
// completely clear of skylight columns (+/-8.2, 28.2/43.8), runners, portals, Directory & Pedestal.
//
// Tiered visual scale hierarchy (targetSpan in metres):
//   0.56..0.76  Colossal heroes & hero flagships (Fenrir, Venturer, Warspite, Gill-M, Coastal Marshall, Thornback)
//   0.36..0.48  Capital escorts & major fortifications (Manticore, Marshall escorts, Bunker, Radar, Tower)
//   0.26..0.34  Landers, transports, heavy bombers, Dominator
//   0.22..0.26  Battle Engines & walkers
//   0.18..0.21  Main battle tanks
//   0.16..0.19  Deployed turrets & agile strike fighters
static const DioramaSpec kDioramas[kDioramaCount] = {
    // 1. Southwest Atrium Quadrant - Coastal Beachhead Assault (15 tiered units)
    // Oriented so the visitor at the +X aisle lectern looks UP the assault from the turquoise bay
    // and sunlit beachhead (+X foreground) up into the fortified Muspell limestone ridge (-X background).
    {
        kThemeCoastal,
        "Coastal Beachhead Assault",
        "Living Tabletop Diorama I - Forseti Landing",
        "Forseti warships and armour storm a fortified Muspell island ridge beneath circling F-24 cover.",
        -11.4f, 32.2f, 1.0f, 0.0f,
        15u,
        {
            // stem,          forse, fallback,       motion,            bx,     by,     bz,     amp,    spd,    hdg,     ph,    bank,  span,  aim, water, air,   hFr,   yawOff, frame
            // Hero flagship + bow-in amphibious landers in the +X turquoise bay
            {"fs_marshall",   true,  kShapeShip,     kMotionHoverShip,   1.04f, -0.50f,  0.000f, 0.025f, 0.82f,  0.89f,  0.35f, 0.00f, 0.58f,  -1, true,  false, 0.62f, 0.0f,   0u},
            {"flander",       true,  kShapeShip,     kMotionHoverShip,   0.56f,  0.06f,  0.000f, 0.022f, 0.72f,  1.17f,  0.50f, 0.00f, 0.30f,  -1, true,  false, 0.55f, 0.0f,   0u},
            {"flander",       true,  kShapeShip,     kMotionHoverShip,   0.40f, -0.78f,  0.000f, 0.022f, 0.68f,  1.17f,  1.65f, 0.00f, 0.30f,  -1, true,  false, 0.55f, 0.0f,   0u},
            // Frontline Forseti beachhead armour & Muspell ridge defenders (purposeful tactical advance with dwell)
            {"fpulsetank",    true,  kShapeTank,     kMotionPatrol,     -0.22f, -0.20f, -0.003f, 0.085f, 0.72f,  1.78f,  0.15f, 0.00f, 0.19f,  10, false, false, 0.72f, 0.0f,   0u},
            {"f_battletank",  true,  kShapeTank,     kMotionPatrol,     -0.08f,  0.34f, -0.003f, 0.085f, 0.64f,  1.96f,  1.70f, 0.00f, 0.20f,   7, false, false, 0.72f, 0.0f,   0u},
            {"fbeamtank",     true,  kShapeTank,     kMotionPatrol,      0.26f,  0.88f, -0.003f, 0.080f, 0.68f,  1.50f,  2.85f, 0.00f, 0.20f,  11, false, false, 0.74f, 0.0f,   0u},
            {"f_be1",         true,  kShapeWalker,   kMotionPatrol,     -0.26f,  0.68f, -0.003f, 0.085f, 0.78f,  2.02f,  2.40f, 0.00f, 0.25f,   9, false, false, 0.66f, 0.0f,   0u},
            {"mtank",         false, kShapeTank,     kMotionPatrol,     -0.62f,  0.10f, -0.003f, 0.080f, 0.66f, -1.16f,  1.15f, 0.00f, 0.20f,   4, false, false, 0.72f, 0.0f,   0u},
            {"gunwalker",     false, kShapeWalker,   kMotionPatrol,     -0.60f, -0.58f, -0.003f, 0.080f, 0.74f, -0.79f,  0.80f, 0.00f, 0.23f,   3, false, false, 0.68f, 0.0f,   0u},
            // Fortified -X limestone ridge bunker & deployed Muspell turrets (frame 14 open!)
            {"M_bunker",      false, kShapeFortress, kMotionStatic,     -1.02f,  0.30f, -0.004f, 0.000f, 0.00f, -1.53f,  0.00f, 0.00f, 0.40f,   4, false, false, 0.56f, 0.0f,   0u},
            {"mt_laser",      false, kShapeFortress, kMotionTurretSweep,-0.92f, -0.30f, -0.003f, 0.220f, 0.86f, -1.43f,  0.60f, 0.00f, 0.19f,   3, false, false, 0.64f, 0.0f,  14u},
            {"mt_artillery",  false, kShapeFortress, kMotionTurretSweep,-0.64f,  0.94f, -0.003f, 0.220f, 0.74f, -2.16f,  1.90f, 0.00f, 0.19f,   1, false, false, 0.68f, 0.0f,  14u},
            // Air cover: lower paired dogfight chase (F-24 behind Lightning) + off-centre high cover F-24
            {"fa_f24",        true,  kShapeJet,      kMotionOrbit,       0.06f, -0.04f,  0.700f, 1.100f,  1.12f,  0.00f,  0.20f, 0.40f, 0.18f,  -1, false, true,  0.50f, 0.0f,   0u},
            {"fa_f24",        true,  kShapeJet,      kMotionOrbit,      -0.10f,  0.08f,  0.980f, 0.860f, -1.18f,  0.00f,  3.10f, 0.42f, 0.18f,  -1, false, true,  0.50f, 0.0f,   0u},
            {"muspfite",      false, kShapeJet,      kMotionOrbit,       0.06f, -0.04f,  0.700f, 1.100f,  1.12f,  0.00f,  0.66f, 0.40f, 0.18f,  -1, false, true,  0.50f, 0.0f,   0u},
        },
        14u,
        {
            {0u,  9u, 0xff5ceeffu, 0.32f, 1.60f, 0.00f, kTracerArtillery}, // Marshall salvo -> Bunker
            {0u, 11u, 0xff62f0ffu, 0.28f, 1.75f, 0.85f, kTracerArtillery}, // Marshall salvo -> Artillery Turret
            {3u, 10u, 0xff4ee8ffu, 0.00f, 1.05f, 0.10f, kTracerPulse},     // Sabre -> Laser Turret
            {4u,  7u, 0xff5ceeffu, 0.04f, 1.25f, 0.45f, kTracerPulse},     // Broadsword -> Growler
            {5u, 11u, 0xff7af6ffu, 0.00f, 1.40f, 0.25f, kTracerBeam},      // Bardiche beam -> Artillery
            {6u,  9u, 0xff68f2ffu, 0.03f, 1.10f, 0.72f, kTracerPulse},     // Aquila -> Bunker
            {7u,  4u, 0xffff5830u, 0.04f, 1.35f, 0.90f, kTracerPulse},     // Growler -> Broadsword
            {8u,  3u, 0xffff6432u, 0.00f, 1.15f, 0.35f, kTracerPulse},     // Cerberus -> Sabre
            {10u, 3u, 0xffff3c2eu, 0.00f, 1.30f, 0.20f, kTracerBeam},      // Laser Turret -> Sabre
            {11u, 1u, 0xffff9e38u, 0.30f, 1.65f, 0.60f, kTracerArtillery}, // Artillery -> Lander 1
            {12u,14u, 0xff64f0ffu, 0.00f, 0.92f, 0.15f, kTracerPulse},     // Low F-24 tail chase -> Lightning
            {12u, 9u, 0xff78f6ffu, 0.00f, 1.20f, 0.55f, kTracerPulse},     // Low F-24 strafing pass -> Bunker
            {13u,11u, 0xff6cf4ffu, 0.00f, 1.15f, 0.40f, kTracerPulse},     // High F-24 strafing pass -> Artillery
            {14u, 0u, 0xffff5030u, 0.00f, 1.10f, 0.65f, kTracerPulse},     // Lightning strafing pass -> Marshall
        }
    },

    // 2. Southeast Atrium Quadrant - Volcanic Foundry Siege (15 tiered units)
    {
        kThemeVolcanic,
        "Volcanic Foundry Siege",
        "Living Tabletop Diorama II - Muspell Bastion",
        "Warspite and Muspell walkers hold a lava-split basalt caldera against Forseti assault wings.",
        11.4f, 32.2f, -1.0f, 0.0f,
        15u,
        {
            // Central volcanic bastion hero turned toward the western Forseti assault
            {"BOSS-warspite",   false, kShapeFortress, kMotionStatic,       0.24f,  0.18f, -0.004f, 0.000f, 0.00f,  1.45f,  0.00f, 0.00f, 0.68f,   5, false, false, 0.54f, 0.0f,   0u},
            // Muspell bastion walkers & Forseti western-ridge assault force (all clear of lava channels!)
            {"guncrab",         false, kShapeWalker,   kMotionPatrol,       0.96f, -0.18f, -0.003f, 0.085f, 0.58f,  1.65f,  1.50f, 0.00f, 0.33f,   7, false, false, 0.64f, 0.0f,   0u},
            {"gunwalker2",      false, kShapeWalker,   kMotionPatrol,      -0.04f, -0.58f, -0.003f, 0.085f, 0.68f,  1.36f,  0.30f, 0.00f, 0.24f,   7, false, false, 0.66f, 0.0f,   0u},
            {"gunwalker",       false, kShapeWalker,   kMotionPatrol,       0.94f,  0.44f, -0.003f, 0.085f, 0.74f,  1.18f,  2.10f, 0.00f, 0.23f,   6, false, false, 0.68f, 0.0f,   0u},
            {"m_be1",           false, kShapeWalker,   kMotionPatrol,       0.56f,  0.88f, -0.003f, 0.085f, 0.80f,  1.40f,  2.60f, 0.00f, 0.25f,   6, false, false, 0.66f, 0.0f,   0u},
            {"f_be1",           true,  kShapeWalker,   kMotionPatrol,      -1.06f,  0.34f, -0.003f, 0.085f, 0.78f, -1.69f,  0.60f, 0.00f, 0.25f,   0, false, false, 0.66f, 0.0f,   0u},
            {"fbeamtank",       true,  kShapeTank,     kMotionPatrol,      -0.62f,  1.08f, -0.003f, 0.085f, 0.62f, -2.38f,  1.15f, 0.00f, 0.20f,   0, false, false, 0.74f, 0.0f,   0u},
            {"fplasmatank",     true,  kShapeTank,     kMotionPatrol,      -1.14f, -0.34f, -0.003f, 0.085f, 0.58f, -1.21f,  0.20f, 0.00f, 0.19f,   0, false, false, 0.72f, 0.0f,   0u},
            // Static radar building (scaled 0.40m, NEVER spins!) + deployed Muspell turrets (frame 14 open!)
            {"MB_radarstation", false, kShapeFortress, kMotionStatic,       0.64f, -1.02f, -0.004f, 0.000f, 0.00f,  1.10f,  0.00f, 0.00f, 0.40f,   7, false, false, 0.62f, 0.0f,   0u},
            {"mt_laser",        false, kShapeFortress, kMotionTurretSweep,  0.14f, -1.02f, -0.003f, 0.220f, 0.90f,  1.08f,  1.80f, 0.00f, 0.19f,   7, false, false, 0.64f, 0.0f,  14u},
            {"mt_flak",         false, kShapeFortress, kMotionTurretSweep,  1.06f,  0.88f, -0.003f, 0.080f, 1.02f,  2.26f,  0.40f, 0.00f, 0.19f,  12, false, false, 0.68f, 0.0f,  14u},
            // Air wings: lower caldera-rim fighter ring (0.68m, clears Warspite laterally!) + upper heavy bomber (0.96m, above spire!)
            {"fa_xf24",         true,  kShapeJet,      kMotionOrbit,        0.00f,  0.00f,  0.680f, 1.140f,  1.12f,  0.00f,  0.20f, 0.42f, 0.18f,  -1, false, true,  0.50f, 0.0f,   0u},
            {"fa_heavy_bomber", true,  kShapeJet,      kMotionOrbit,       -0.50f, -0.30f,  0.960f, 0.720f, -0.92f,  0.00f,  0.40f, 0.26f, 0.34f,  -1, false, true,  0.46f, 0.0f,   0u},
            {"fa_a15b",         true,  kShapeJet,      kMotionOrbit,        0.00f,  0.00f,  0.680f, 1.140f,  1.12f,  0.00f,  3.54f, 0.36f, 0.19f,  -1, false, true,  0.50f, 0.0f,   0u},
            {"m_atf",           false, kShapeJet,      kMotionOrbit,        0.00f,  0.00f,  0.680f, 1.140f,  1.12f,  0.00f,  0.64f, 0.42f, 0.18f,  -1, false, true,  0.50f, 0.0f,   0u},
        },
        15u,
        {
            {11u,14u, 0xff5ceeffu, 0.00f, 0.90f, 0.10f, kTracerPulse},     // Venom tail chase -> Storm
            {12u, 0u, 0xff70f4ffu, 0.14f, 1.15f, 0.10f, kTracerArtillery}, // High Monitor Bomber run -> Warspite
            {13u, 1u, 0xff62f0ffu, 0.00f, 0.96f, 0.15f, kTracerPulse},     // Penetrator pass -> Dominator
            {5u,  0u, 0xff58ecffu, 0.00f, 1.10f, 0.45f, kTracerPulse},     // Aquila -> Warspite
            {6u,  0u, 0xff7cf8ffu, 0.00f, 1.35f, 0.20f, kTracerBeam},      // Bardiche beam -> Warspite
            {7u,  0u, 0xff66f2ffu, 0.30f, 1.70f, 0.85f, kTracerArtillery}, // Archer mortar -> Warspite
            {0u, 11u, 0xffff9a30u, 0.00f, 1.15f, 0.35f, kTracerFlak},      // Warspite flak -> Venom
            {0u,  5u, 0xffff422eu, 0.00f, 1.45f, 0.75f, kTracerBeam},      // Warspite beam -> Aquila
            {1u,  7u, 0xffffaa3cu, 0.18f, 1.55f, 0.25f, kTracerArtillery}, // Dominator salvo -> Archer
            {2u,  7u, 0xffff5c34u, 0.00f, 1.20f, 0.55f, kTracerPulse},     // Marauder -> Archer
            {3u,  6u, 0xffff6030u, 0.00f, 1.32f, 0.72f, kTracerPulse},     // Cerberus flank fire -> Bardiche (clears Warspite!)
            {4u,  6u, 0xffff6030u, 0.00f, 1.25f, 0.95f, kTracerPulse},     // Muspell BE -> Bardiche
            {9u,  7u, 0xffff4230u, 0.00f, 1.30f, 0.15f, kTracerBeam},      // Laser Turret -> Archer
            {10u,12u, 0xffffb040u, 0.00f, 0.90f, 0.50f, kTracerFlak},      // Flak Turret live track -> Bomber
            {14u, 5u, 0xffff5434u, 0.00f, 0.98f, 0.25f, kTracerPulse},     // Storm strafing pass -> Aquila
        }
    },

    // 3. Northwest Atrium Quadrant - Skycarrier Fleet Clash (14 tiered units)
    {
        kThemeSkycarrier,
        "Skycarrier Fleet Clash",
        "Living Tabletop Diorama III - High-Altitude Engagement",
        "Venturer and Fenrir trade broadsides above open seas as fighters bank through cloud decks.",
        -11.4f, 47.6f, 1.0f, 0.0f,
        14u,
        {
            // Two colossal airborne Skycarriers on asymmetrical staggered passing BROADSIDE courses (10cm altitude gap!)
            {"boss-fenrir",  false, kShapeShip, kMotionHoverShip,   0.48f,  0.40f,  0.520f, 0.025f, 0.68f,  0.58f,  0.40f, 0.00f, 0.74f,  -1, false, true,  0.52f, 0.0f,   0u},
            {"f_ventura",    true,  kShapeShip, kMotionHoverShip,  -0.38f, -0.22f,  0.420f, 0.025f, 0.74f, -2.56f,  2.10f, 0.00f, 0.70f,  -1, false, true,  0.52f, 0.0f,   0u},
            // Asymmetrical escort warships seated at waterline on the calm sapphire ocean below
            {"fs_marshall",  true,  kShapeShip, kMotionHoverShip,  -0.98f,  0.62f,  0.000f, 0.025f, 0.82f, -2.11f,  0.20f, 0.00f, 0.42f,  -1, true,  false, 0.60f, 0.0f,   0u},
            {"m_battleship", false, kShapeShip, kMotionHoverShip,   0.92f, -0.66f,  0.000f, 0.025f, 0.76f,  1.03f,  3.30f, 0.00f, 0.42f,  -1, true,  false, 0.60f, 0.0f,   0u},
            // Hovering transports staggered asymmetrically ABOVE the 0.24m cloud banks and clear of both Skycarriers
            {"f_lifter",     true,  kShapeJet,  kMotionHoverShip,  -0.92f, -0.82f,  0.390f, 0.024f, 0.96f, -0.85f,  0.70f, 0.00f, 0.30f,  -1, false, true,  0.50f, 0.0f,   0u},
            {"m_dropship",   false, kShapeJet,  kMotionHoverShip,   0.82f,  0.94f,  0.410f, 0.024f, 0.90f,  2.29f,  2.40f, 0.00f, 0.30f,  -1, false, true,  0.50f, 0.0f,   0u},
            {"fs_cargo",     true,  kShapeShip, kMotionHoverShip,  -0.22f,  1.08f,  0.000f, 0.024f, 0.70f, -1.89f,  5.40f, 0.00f, 0.34f,  -1, true,  false, 0.56f, 0.0f,   0u},
            // Lower air band (0.71m, off-centre orbit breaking bullseye symmetry, ALL +1.10 rad/s CCW)
            {"m_groundat",   false, kShapeJet,  kMotionOrbit,      -0.06f, -0.04f,  0.710f, 1.180f,  1.10f,  0.00f,  2.85f, 0.36f, 0.19f,  -1, false, true,  0.50f, 0.0f,   0u},
            {"fa_f24",       true,  kShapeJet,  kMotionOrbit,      -0.06f, -0.04f,  0.710f, 1.180f,  1.10f,  0.00f,  0.00f, 0.44f, 0.18f,  -1, false, true,  0.50f, 0.0f,   0u},
            {"muspfite",     false, kShapeJet,  kMotionOrbit,      -0.06f, -0.04f,  0.710f, 1.180f,  1.10f,  0.00f,  0.46f, 0.44f, 0.18f,  -1, false, true,  0.50f, 0.0f,   0u},
            {"muspfite",     false, kShapeJet,  kMotionOrbit,      -0.06f, -0.04f,  0.710f, 1.180f,  1.10f,  0.00f,  5.82f, 0.44f, 0.18f,  -1, false, true,  0.50f, 0.0f,   0u},
            // Upper air band (0.99m, slightly offset NE, ALL -1.16 rad/s CW - 0.28m above lower band!)
            {"fa_f24",       true,  kShapeJet,  kMotionOrbit,       0.08f,  0.06f,  0.990f, 0.860f, -1.16f,  0.00f,  1.52f, 0.46f, 0.18f,  -1, false, true,  0.50f, 0.0f,   0u},
            {"fa_xf24",      true,  kShapeJet,  kMotionOrbit,       0.08f,  0.06f,  0.990f, 0.860f, -1.16f,  0.00f,  0.60f, 0.46f, 0.18f,  -1, false, true,  0.50f, 0.0f,   0u},
            {"m_atf",        false, kShapeJet,  kMotionOrbit,       0.08f,  0.06f,  0.990f, 0.860f, -1.16f,  0.00f,  1.06f, 0.46f, 0.18f,  -1, false, true,  0.50f, 0.0f,   0u},
        },
        14u,
        {
            {0u,  1u, 0xffff422cu, 0.00f, 1.45f, 0.10f, kTracerBeam},      // Fenrir broadside beam -> Venturer
            {1u,  0u, 0xff5ceeffu, 0.00f, 1.35f, 0.55f, kTracerBeam},      // Venturer broadside -> Fenrir
            {0u,  4u, 0xffff8c30u, 0.00f, 1.30f, 0.85f, kTracerFlak},      // Fenrir AA -> Highside
            {1u,  5u, 0xff68f2ffu, 0.00f, 1.25f, 0.25f, kTracerPulse},     // Venturer AA -> Thunder
            {2u,  3u, 0xff5ceeffu, 0.28f, 1.75f, 0.00f, kTracerArtillery}, // Marshall -> Manticore
            {3u,  2u, 0xffffa63cu, 0.30f, 1.85f, 0.70f, kTracerArtillery}, // Manticore -> Marshall
            {2u,  0u, 0xff70f4ffu, 0.00f, 1.50f, 0.40f, kTracerFlak},      // Marshall AA -> Fenrir
            {8u,  9u, 0xff52ecffu, 0.00f, 0.90f, 0.00f, kTracerPulse},     // Low F-24 tail chase -> Lightning 1
            {9u,  2u, 0xffff4e34u, 0.00f, 1.15f, 0.35f, kTracerPulse},     // Lightning 1 strafe -> Marshall
            {10u, 8u, 0xffff6034u, 0.00f, 0.92f, 0.45f, kTracerPulse},     // Lightning 2 tail chase -> Low F-24
            {11u,13u, 0xff6cf4ffu, 0.00f, 0.88f, 0.20f, kTracerPulse},     // High F-24 tail chase -> Storm
            {12u, 5u, 0xff78f8ffu, 0.00f, 1.15f, 0.80f, kTracerPulse},     // Venom strafe -> Thunder dropship
            {13u,12u, 0xffff5836u, 0.00f, 0.88f, 0.50f, kTracerPulse},     // Storm tail chase -> Venom
            {7u,  4u, 0xffff6c34u, 0.00f, 1.25f, 0.90f, kTracerPulse},     // Enforcer strafe -> Highside lifter
        }
    },

    // 4. Northeast Atrium Quadrant - Nautilus Gill-M Ambush (14 tiered units, equatorial reef!)
    {
        kThemeNautilus,
        "Nautilus Gill-M Ambush",
        "Living Tabletop Diorama IV - Equatorial Reef Sea Battle",
        "Gill-M and a Thornback submarine ambush Forseti warships across equatorial reef coves.",
        11.4f, 47.6f, -1.0f, 0.0f,
        14u,
        {
            // Seabed-wading Gill-M facing Forseti fleet + half-submerged waterline M_submarine clear of reefs
            {"boss_gill-m",      false, kShapeFortress,  kMotionHoverShip,   0.04f, -0.04f, -0.008f, 0.012f, 0.62f,  2.21f,  0.40f, 0.00f, 0.66f,   2, false, false, 0.56f, 0.0f,   0u},
            {"M_submarine",      false, kShapeSubmarine, kMotionHoverShip,   0.76f, -0.44f, -0.004f, 0.020f, 0.58f,  1.42f,  2.45f, 0.00f, 0.56f,  -1, true,  false, 0.58f, 0.0f,   0u},
            // Frontline waterline warships & open-lagoon lander (never beached!)
            {"fs_marshall",      true,  kShapeShip,      kMotionHoverShip,  -0.82f, -0.68f,  0.000f, 0.022f, 0.82f, -0.92f,  0.60f, 0.00f, 0.48f,  -1, true,  false, 0.60f, 0.0f,   0u},
            {"fs_marshall",      true,  kShapeShip,      kMotionHoverShip,  -1.14f, -0.14f,  0.000f, 0.022f, 0.78f, -1.72f,  5.90f, 0.00f, 0.46f,  -1, true,  false, 0.60f, 0.0f,   0u},
            {"m_battleship",     false, kShapeShip,      kMotionHoverShip,   0.04f, -1.06f,  0.000f, 0.022f, 0.74f,  1.15f,  1.90f, 0.00f, 0.46f,  -1, true,  false, 0.60f, 0.0f,   0u},
            {"flander",          true,  kShapeShip,      kMotionHoverShip,  -0.24f,  0.52f,  0.000f, 0.022f, 0.86f, -2.68f,  5.40f, 0.00f, 0.30f,  -1, true,  false, 0.55f, 0.0f,   0u},
            // Broad flat-topped NW & NE volcanic-reef mesa defenders (slope < 12 deg!)
            {"fpulsetank",       true,  kShapeTank,      kMotionPatrol,     -0.86f,  0.96f, -0.003f, 0.080f, 0.64f, -2.41f,  0.80f, 0.00f, 0.19f,   0, false, false, 0.72f, 0.0f,   0u},
            {"f_be1",            true,  kShapeWalker,    kMotionPatrol,      0.76f,  0.84f, -0.003f, 0.080f, 0.72f,  3.14f,  2.20f, 0.00f, 0.25f,   1, false, false, 0.66f, 0.0f,   0u},
            // Reef headland control tower & turrets (ft_pulse gets explicit +kPi mesh yaw correction & live AA tracking!)
            {"fb_control_tower", true,  kShapeFortress,  kMotionStatic,      1.18f,  0.82f, -0.004f, 0.000f, 0.00f,  2.55f,  0.00f, 0.00f, 0.38f,   0, false, false, 0.64f, 0.0f,   0u},
            {"ft_beam",          true,  kShapeFortress,  kMotionTurretSweep,-1.22f,  0.78f, -0.003f, 0.220f, 0.88f, -2.14f,  1.20f, 0.00f, 0.19f,   0, false, false, 0.66f, 0.0f,   0u},
            {"ft_pulse",         true,  kShapeFortress,  kMotionTurretSweep, 0.84f,  1.24f, -0.003f, 0.080f, 0.94f,  2.54f,  2.40f, 0.00f, 0.18f,  12, false, false, 0.66f, kPi,    0u},
            // Lower torpedo striker (clears NE mesa & control tower!) + upper paired chase (F-24 pursuing Sky Tyrant!)
            {"fa_a15b",          true,  kShapeJet,       kMotionOrbit,      -0.18f,  0.08f,  0.700f, 0.880f,  1.12f,  0.00f,  2.60f, 0.38f, 0.19f,  -1, false, true,  0.50f, 0.0f,   0u},
            {"m_bomber",         false, kShapeJet,       kMotionOrbit,       0.04f,  0.04f,  0.980f, 0.880f, -1.04f,  0.00f,  0.80f, 0.30f, 0.32f,  -1, false, true,  0.48f, 0.0f,   0u},
            {"fa_f24",           true,  kShapeJet,       kMotionOrbit,       0.04f,  0.04f,  0.980f, 0.880f, -1.04f,  0.00f,  1.32f, 0.44f, 0.18f,  -1, false, true,  0.50f, 0.0f,   0u},
        },
        13u,
        {
            {2u,  0u, 0xff5ceeffu, 0.30f, 1.65f, 0.00f, kTracerArtillery}, // Marshall 1 salvo -> Gill-M
            {3u,  1u, 0xff64f0ffu, 0.28f, 1.75f, 0.55f, kTracerArtillery}, // Marshall 2 salvo -> Thornback
            {4u,  2u, 0xffffa63cu, 0.32f, 1.80f, 0.65f, kTracerArtillery}, // Manticore salvo -> Marshall 1
            {1u,  3u, 0xffff7a30u, 0.26f, 1.70f, 0.30f, kTracerArtillery}, // Thornback missile -> Marshall 2
            {0u,  2u, 0xffff4234u, 0.00f, 1.40f, 0.35f, kTracerBeam},      // Gill-M bio-beam -> Marshall 1
            {0u,  3u, 0xffff6438u, 0.00f, 1.50f, 0.95f, kTracerPulse},     // Gill-M burst -> Marshall 2 (in forward arc!)
            {6u,  0u, 0xff50e8ffu, 0.00f, 1.15f, 0.20f, kTracerPulse},     // Sabre -> Gill-M
            {7u,  1u, 0xff6af4ffu, 0.04f, 1.20f, 0.70f, kTracerPulse},     // Aquila -> Thornback
            {9u,  0u, 0xff78f8ffu, 0.00f, 1.35f, 0.45f, kTracerBeam},      // Beam Turret -> Gill-M
            {10u,12u, 0xff58e8ffu, 0.00f, 0.90f, 0.15f, kTracerFlak},      // Pulse Turret AA live track -> Sky Tyrant
            {11u, 1u, 0xff6af4ffu, 0.08f, 0.95f, 0.15f, kTracerPulse},     // Penetrator torpedo run -> Thornback
            {12u, 8u, 0xffff6c34u, 0.18f, 1.60f, 0.25f, kTracerArtillery}, // Sky Tyrant -> Control Tower
            {13u,12u, 0xff62f0ffu, 0.00f, 0.92f, 0.50f, kTracerPulse},     // F-24 tail chase -> Sky Tyrant
        }
    },
};

// Waterline surface height (metres above kTabletopZ), seated cleanly INSIDE the 1.082m bronze
// basin containment curb (1.050 + 0.026 = 1.076m, 6mm below curb lip, 10mm below glass bezel).
inline float WaterHeight(Theme theme) {
    switch (theme) {
    case kThemeCoastal:
    case kThemeNautilus:
        return 0.026f;
    case kThemeSkycarrier:
        return 0.024f;
    default:
        return 0.0f;
    }
}

// Globally Lipschitz-continuous lava-channel distance function for Diorama II (Volcanic Foundry Siege)
// so terrain carving, scorched-bank colouring, and floor-hugging molten magma stay 100% aligned with
// zero vertical discontinuity cliffs.
inline float VolcanicLavaDistance(float rx, float ry) {
    // Primary S-curved lava canyon separating western Forseti ridges from Warspite's caldera.
    const float c0 = std::fabs(rx * 0.78f - ry * 0.62f + 0.22f * std::sin(ry * 2.4f) + 0.38f);
    // Eastern branching fissure draining toward SE caldera rim (smooth taper for rx < 0.44).
    const float c1Base = std::fabs((rx - 0.30f) * 0.54f + (ry + 0.32f) * 0.84f + 0.10f * std::sin(rx * 3.2f));
    const float c1Cap = rx < 0.44f ? (0.44f - rx) * 0.90f : 0.0f;
    const float c1 = c1Base + c1Cap;
    // Northern branching fissure draining toward NW rim (smooth taper on BOTH ry < 0.52 and rx > -0.30).
    const float c2Base = std::fabs((rx + 0.24f) * 0.50f + (ry - 0.48f) * 0.86f - 0.08f * std::cos(rx * 3.0f));
    const float c2CapY = ry < 0.52f ? (0.52f - ry) * 0.90f : 0.0f;
    const float c2CapX = rx > -0.30f ? (rx + 0.30f) * 0.90f : 0.0f;
    const float c2 = c2Base + c2CapY + c2CapX;
    float d = c0 < c1 ? c0 : c1;
    if (c2 < d) d = c2;
    return d;
}

inline float FlattenTerrainPad(float h, float rx, float ry, float px, float py, float rad, float targetH) {
    const float dx = rx - px;
    const float dy = ry - py;
    const float w = std::exp(-(dx * dx + dy * dy) / (rad * rad));
    return h + (targetH - h) * w;
}

inline float SmoothMesaHill(float rx, float ry, float cx, float cy,
                            float rPlateau, float rOuter, float peakH) {
    const float d = std::sqrt((rx - cx) * (rx - cx) + (ry - cy) * (ry - cy));
    if (d <= rPlateau) return peakH;
    if (d >= rOuter) return 0.0f;
    const float t = (d - rPlateau) / (rOuter - rPlateau);
    return peakH * (1.0f - t * t * (3.0f - 2.0f * t));
}

// Raw un-faded tabletop land height BEFORE rimFade (metres above kTabletopZ).
// Used both by TerrainHeight and by the water/foam mask so dry land meeting the outer rim
// never sprouts a fake coastal water/foam collar when rimFade tapers elevation to 0.
inline float UnfadedLandHeight(Theme theme, float rx, float ry) {
    switch (theme) {
    case kThemeCoastal: {
        // +X turquoise bay (0.0m) curving through a sunlit golden beachhead up into smooth emerald
        // bluffs and a fortified -X limestone ridge (up to 0.49m), with flat tactical pads.
        const float shore = -rx * 0.78f + ry * 0.34f + 0.14f * std::sin(ry * 2.1f);
        if (shore <= -0.22f) return 0.0f;
        const float t = Clamp01F((shore + 0.22f) / 1.55f);
        const float rise = 0.42f * (1.25f * t - 0.25f * t * t);
        const float undul = 0.032f * std::sin(rx * 2.4f + 0.4f) * std::cos(ry * 2.2f)
                          * SmoothStepF(0.10f, 0.38f, t);
        const float peakNW = 0.085f * std::exp(-((rx + 0.92f) * (rx + 0.92f) + (ry - 0.56f) * (ry - 0.56f)) * 1.9f);
        float h = rise + undul + peakNW;
        // Gentle tactical plateaus under M_bunker (-1.02, 0.30), mt_laser (-0.92, -0.30), mt_artillery (-0.64, 0.94).
        h = FlattenTerrainPad(h, rx, ry, -1.02f,  0.30f, 0.34f, 0.39f);
        h = FlattenTerrainPad(h, rx, ry, -0.92f, -0.30f, 0.26f, 0.26f);
        h = FlattenTerrainPad(h, rx, ry, -0.64f,  0.94f, 0.26f, 0.35f);
        return h < 0.0f ? 0.0f : (h > 0.51f ? 0.51f : h);
    }
    case kThemeVolcanic: {
        // Sculpted obsidian basalt caldera split by 3 smooth branching molten lava channels,
        // central raised Warspite bastion mesa, and natural outer caldera rim ridges (up to 0.50m).
        const float r = std::sqrt(rx * rx + ry * ry);
        const float mesa = 0.28f * std::exp(-((rx - 0.24f) * (rx - 0.24f) + (ry - 0.18f) * (ry - 0.18f)) * 1.75f);
        const float rimRing = 0.21f * std::exp(-((r - 1.18f) * (r - 1.18f)) * 3.0f)
                            * (0.76f + 0.24f * std::sin(std::atan2(ry, rx) * 5.0f + 0.8f));
        const float crag = 0.075f * (0.5f + 0.5f * std::sin(rx * 2.8f + 0.3f) * std::cos(ry * 2.6f - 0.4f));
        float raw = 0.10f + mesa + rimRing + crag;
        // Gentle tactical shelves under Warspite, radar station, turrets, and Archer plasma tank.
        raw = FlattenTerrainPad(raw, rx, ry,  0.24f,  0.18f, 0.38f, 0.41f);
        raw = FlattenTerrainPad(raw, rx, ry,  0.64f, -1.02f, 0.32f, 0.30f);
        raw = FlattenTerrainPad(raw, rx, ry,  0.14f, -1.02f, 0.26f, 0.26f);
        raw = FlattenTerrainPad(raw, rx, ry,  1.06f,  0.88f, 0.26f, 0.28f);
        raw = FlattenTerrainPad(raw, rx, ry, -1.14f, -0.34f, 0.30f, 0.29f);
        const float lavaD = VolcanicLavaDistance(rx, ry);
        const float cut = lavaD < 0.22f ? (lavaD / 0.22f) : 1.0f;
        const float smoothCut = cut * cut * (3.0f - 2.0f * cut);
        const float h = 0.015f + raw * smoothCut;
        return h < 0.0f ? 0.0f : (h > 0.52f ? 0.52f : h);
    }
    case kThemeSkycarrier: {
        // Deep calm sapphire ocean with layered gentle sea swells below cloud decks.
        const float s1 = 0.016f * (1.0f + std::sin(rx * 3.2f + ry * 2.1f));
        const float s2 = 0.007f * (1.0f + std::cos(rx * 4.8f - ry * 3.9f));
        return s1 + s2;
    }
    case kThemeNautilus: {
        // Equatorial Nautilus flat-topped volcanic-reef headlands framing an open turquoise lagoon.
        const float nwMesa = SmoothMesaHill(rx, ry, -0.98f,  0.96f, 0.34f, 0.80f, 0.45f);
        const float neMesa = SmoothMesaHill(rx, ry,  0.94f,  0.96f, 0.38f, 0.88f, 0.46f);
        const float seReef = SmoothMesaHill(rx, ry,  1.36f, -1.04f, 0.12f, 0.44f, 0.22f);
        const float base = nwMesa + neMesa + seReef;
        if (base <= 0.0f) return 0.0f;
        const float crag = 0.016f * std::sin(rx * 3.4f) * std::cos(ry * 3.2f)
                         * SmoothStepF(0.08f, 0.28f, base) * (1.0f - SmoothStepF(0.36f, 0.44f, base));
        const float h = base + crag;
        return h < 0.0f ? 0.0f : (h > 0.50f ? 0.50f : h);
    }
    default:
        return 0.0f;
    }
}

// Deterministic sculpted tabletop terrain height (metres above kTabletopZ, 0.00..0.52m).
inline float TerrainHeight(Theme theme, float rx, float ry) {
    const float r = std::sqrt(rx * rx + ry * ry);
    if (r >= kTerrainRadius) return 0.0f;
    const float rr = r / kTerrainRadius;
    const float rimFade = rr < 0.86f ? 1.0f : (1.0f - (rr - 0.86f) / 0.14f);
    const float fade = rimFade < 0.0f ? 0.0f : (rimFade * rimFade * (3.0f - 2.0f * rimFade));
    const float h = UnfadedLandHeight(theme, rx, ry) * fade;
    return h < 0.0f ? 0.0f : (h > 0.52f ? 0.52f : h);
}

// Compute exact slope-conforming pitch and roll (clamped to +/-0.35 rad) for a grounded unit
// at (rx, ry) facing retail yawRad so its local -Z up vector matches the terrain surface normal.
inline void GroundAlign(Theme theme, float rx, float ry, float yawRad,
                        float *outPitchRad, float *outRollRad) {
    const float eps = 0.04f;
    const float gx = (TerrainHeight(theme, rx + eps, ry) - TerrainHeight(theme, rx - eps, ry)) / (2.0f * eps);
    const float gy = (TerrainHeight(theme, rx, ry + eps) - TerrainHeight(theme, rx, ry - eps)) / (2.0f * eps);
    // Horizontal nose (+Y) = (-sin(yaw), cos(yaw)), starboard (+X) = (cos(yaw), sin(yaw)) = (fy, -fx)
    const float fx = -std::sin(yawRad);
    const float fy =  std::cos(yawRad);
    const float slopeFwd = gx * fx + gy * fy;
    const float slopeRight = gx * fy - gy * fx;
    float pitch = -std::atan(slopeFwd);
    float roll = std::atan(slopeRight * std::cos(pitch));
    constexpr float kMaxTilt = 0.35f;
    if (pitch < -kMaxTilt) pitch = -kMaxTilt;
    if (pitch >  kMaxTilt) pitch =  kMaxTilt;
    if (roll  < -kMaxTilt) roll  = -kMaxTilt;
    if (roll  >  kMaxTilt) roll  =  kMaxTilt;
    if (outPitchRad) *outPitchRad = pitch;
    if (outRollRad)  *outRollRad  = roll;
}

// Maximum safe horizontal radius inside the hemispherical crystal dome at height zAboveTabletop.
inline float DomeHorizontalRadius(float zAboveTabletop) {
    const float domeH = kDomeTopZ - kTabletopZ;
    const float u = zAboveTabletop / domeH;
    if (u <= 0.0f) return kDomeRadius;
    if (u >= 1.0f) return 0.0f;
    return kDomeRadius * std::sqrt(1.0f - u * u);
}

struct UnitPose {
    float dx, dy, dz;       // relative to table centre; dz is positive upward above kTabletopZ
    float yawRad;
    float pitchRad;
    float rollRad;
};

inline void EvaluateUnitPoseWithAim(Theme theme, const UnitSpec &u, float simTime,
                                    bool hasAim, float aimX, float aimY, UnitPose *out) {
    if (!out) return;
    float dx = u.baseX;
    float dy = u.baseY;
    float dz = u.baseZ;
    const float centerYaw = hasAim ? HeadingToRetailYaw(aimX - u.baseX, aimY - u.baseY) : u.headingRad;
    float yaw = centerYaw;
    float pitch = 0.0f;
    float roll = 0.0f;
    const float a = simTime * u.speedRad + u.phaseRad;

    switch (u.motion) {
    case kMotionStatic:
        dz = TerrainHeight(theme, dx, dy) + u.baseZ;
        yaw = centerYaw;
        break;
    case kMotionPatrol: {
        // Purposeful tactical advance-and-hold with smooth endpoint dwell + shallow flanking weave.
        const float fx = -std::sin(centerYaw);
        const float fy =  std::cos(centerYaw);
        const float rx =  std::cos(centerYaw);
        const float ry =  std::sin(centerYaw);
        const float s0 = std::sin(a);
        const float dwell = s0 * (1.28f - 0.28f * s0 * s0); // smooth plateau hold at advance & reverse extremes
        const float fwdOff = u.moveAmp * dwell;
        const float latOff = u.moveAmp * 0.22f * std::sin(a * 0.5f + 0.7f);
        dx = u.baseX + fx * fwdOff + rx * latOff;
        dy = u.baseY + fy * fwdOff + ry * latOff;
        dz = TerrainHeight(theme, dx, dy) + u.baseZ;
        yaw = centerYaw + 0.15f * std::cos(a * 0.5f + 0.7f);
        break;
    }
    case kMotionOrbit: {
        const float R = u.moveAmp > 0.05f ? u.moveAmp : 0.05f;
        dx = u.baseX + R * std::cos(a);
        dy = u.baseY + R * std::sin(a);
        dz = u.baseZ + kOrbitBobAmp * std::sin(a * 2.0f);
        const float dir = u.speedRad >= 0.0f ? 1.0f : -1.0f;
        // Nose (+Y) aligns 0 deg along orbital velocity tangent; negative pitch = nose UP in Z-down!
        yaw = (dir > 0.0f) ? a : (a + kPi);
        pitch = -dir * std::atan((2.0f * kOrbitBobAmp * std::cos(a * 2.0f)) / R);
        roll = dir * u.bankRad;
        break;
    }
    case kMotionHoverShip: {
        dx = u.baseX + u.moveAmp * std::sin(a * 0.7f);
        dy = u.baseY + u.moveAmp * 0.6f * std::cos(a * 0.5f);
        if (u.isAirborne) {
            dz = u.baseZ + 0.012f * std::sin(a);
            yaw = centerYaw + 0.025f * std::sin(a * 0.6f);
            pitch = 0.022f * std::cos(a);
            roll = 0.018f * std::sin(a * 1.3f);
        } else if (u.waterlineAnchor) {
            const float waterSurf = (theme == kThemeSkycarrier) ? TerrainHeight(theme, dx, dy) : WaterHeight(theme);
            dz = waterSurf + u.baseZ + 0.004f * std::sin(a);
            yaw = centerYaw + 0.025f * std::sin(a * 0.6f);
            pitch = 0.020f * std::cos(a);
            roll = 0.022f * std::sin(a * 1.3f);
        } else {
            // Seabed-wading amphibious colossus (e.g. Gill-M)
            dz = TerrainHeight(theme, dx, dy) + u.baseZ;
            yaw = centerYaw + 0.06f * std::sin(a * 0.7f);
            pitch = 0.020f * std::cos(a);
            roll = 0.016f * std::sin(a * 1.1f);
        }
        break;
    }
    case kMotionTurretSweep: {
        dz = TerrainHeight(theme, dx, dy) + u.baseZ;
        yaw = centerYaw + u.moveAmp * std::sin(a);
        break;
    }
    }

    // Iterative dome clamp: clamp XY first, then refresh ground/water dz so elevation is never stale!
    for (int iter = 0; iter < 2; ++iter) {
        const float maxR = DomeHorizontalRadius(dz + u.targetSpan * 0.35f) - u.targetSpan * 0.50f - 0.05f;
        const float safeR = maxR > 0.10f ? maxR : 0.10f;
        const float curR = std::sqrt(dx * dx + dy * dy);
        if (curR > safeR && curR > 1e-5f) {
            const float k = safeR / curR;
            dx *= k;
            dy *= k;
            if (!u.isAirborne) {
                if (u.waterlineAnchor) {
                    const float waterSurf = (theme == kThemeSkycarrier) ? TerrainHeight(theme, dx, dy) : WaterHeight(theme);
                    dz = waterSurf + u.baseZ + 0.004f * std::sin(a);
                } else {
                    dz = TerrainHeight(theme, dx, dy) + u.baseZ;
                }
            }
        } else {
            break;
        }
    }

    // Apply exact terrain-slope ground alignment AFTER final XY position is settled.
    if (!u.isAirborne && !u.waterlineAnchor &&
        (u.motion == kMotionStatic || u.motion == kMotionPatrol || u.motion == kMotionTurretSweep)) {
        GroundAlign(theme, dx, dy, yaw, &pitch, &roll);
    }

    out->dx = dx;
    out->dy = dy;
    out->dz = dz;
    out->yawRad = yaw;
    out->pitchRad = pitch;
    out->rollRad = roll;
}

inline void EvaluateUnitPose(const DioramaSpec &d, unsigned unitIdx, float simTime, UnitPose *out) {
    if (!out || unitIdx >= d.unitCount) return;
    const UnitSpec &u = d.units[unitIdx];
    bool hasAim = false;
    float aimX = 0.0f, aimY = 0.0f;
    if (u.aimUnit >= 0 && static_cast<unsigned>(u.aimUnit) < d.unitCount &&
        static_cast<unsigned>(u.aimUnit) != unitIdx) {
        const UnitSpec &tgt = d.units[u.aimUnit];
        hasAim = true;
        if (u.motion == kMotionTurretSweep && tgt.motion == kMotionOrbit) {
            // AA turrets lead by ~0.55s flak flight time so barrels track right along outgoing flak!
            UnitPose leadPose = {};
            EvaluateUnitPoseWithAim(d.theme, tgt, simTime + 0.55f, false, 0.0f, 0.0f, &leadPose);
            aimX = leadPose.dx;
            aimY = leadPose.dy;
        } else {
            aimX = tgt.baseX;
            aimY = tgt.baseY;
        }
    }
    EvaluateUnitPoseWithAim(d.theme, u, simTime, hasAim, aimX, aimY, out);
}

// Single-unit convenience overload (for synthetic units without diorama aimUnit tables).
inline void EvaluateUnitPose(Theme theme, const UnitSpec &u, float simTime, UnitPose *out) {
    EvaluateUnitPoseWithAim(theme, u, simTime, false, 0.0f, 0.0f, out);
}

// Approximate vertical height of a miniature unit from its fallback silhouette class and span.
inline float ApproxUnitHeight(const UnitSpec &u) {
    switch (u.fallback) {
    case kShapeJet:       return u.targetSpan * 0.24f;
    case kShapeShip:      return u.targetSpan * 0.30f;
    case kShapeSubmarine: return u.targetSpan * 0.26f;
    case kShapeWalker:    return u.targetSpan * 0.62f;
    case kShapeFortress:  return u.targetSpan * 0.54f;
    case kShapeTank:
    default:              return u.targetSpan * 0.38f;
    }
}

// Height-scaled muzzle/impact elevation above tabletop (metres) from unit pose & heightFrac.
inline float UnitMuzzleZ(const UnitSpec &u, const UnitPose &p) {
    const float h = ApproxUnitHeight(u);
    if (u.isAirborne) {
        return p.dz + (u.heightFrac - 0.5f) * h;
    }
    return p.dz + u.heightFrac * h;
}

struct TracerSegment {
    bool active;
    float ax, ay, az;       // bolt tail (relative to table centre, Z up above kTabletopZ)
    float bx, by, bz;       // bolt head
    float srcX, srcY, srcZ; // locked shot origin (for curved multi-segment artillery arcs)
    float dstX, dstY, dstZ; // locked shot destination
    float arcHeight;        // parabola peak lift above chord (metres)
    float sTail, sHead;     // normalized arc parameters in [0, 1]
    float cycleU;           // normalized cycle phase in [0, 1)
    float impactX, impactY, impactZ;
    float impactAlpha;      // 0..1 glowing starburst flash strictly AFTER bolt arrival
    float smokeAlpha;       // 0..1 rising soft miniature smoke puff after impact
    float smokeRise;        // upward drift (metres) of trailing smoke puff
    uint32_t colour;
    TracerStyle style;
};

inline void SampleTracerCurve(const TracerSegment &seg, float s, float *ox, float *oy, float *oz) {
    if (ox) *ox = seg.srcX + (seg.dstX - seg.srcX) * s;
    if (oy) *oy = seg.srcY + (seg.dstY - seg.srcY) * s;
    if (oz) *oz = seg.srcZ + (seg.dstZ - seg.srcZ) * s + seg.arcHeight * 4.0f * s * (1.0f - s);
}

// 3D forward fire-cone gate: orbiting aircraft check true 3D nose vector (<= 42 deg including dive/climb),
// patrolling armour checks horizontal hull bearing (<= 42 deg), and sweeping turrets check barrel bearing (<= 18 deg)!
inline bool RigidShooterWithinFireCone(const UnitSpec &shooter, const UnitPose &src,
                                       float dstX, float dstY, float dstZ) {
    const float tx = dstX - src.dx;
    const float ty = dstY - src.dy;
    if (shooter.motion == kMotionOrbit) {
        const float tzWorld = -(dstZ - UnitMuzzleZ(shooter, src)); // world +Z is down
        const float len3 = std::sqrt(tx * tx + ty * ty + tzWorld * tzWorld);
        if (len3 < 1e-5f) return true;
        const float cp = std::cos(src.pitchRad), sp = std::sin(src.pitchRad);
        const float fx = -cp * std::sin(src.yawRad);
        const float fy =  cp * std::cos(src.yawRad);
        const float fz =  sp;
        const float cos3 = (tx * fx + ty * fy + tzWorld * fz) / len3;
        return cos3 >= kRigidFireConeCos;
    }
    if (shooter.motion == kMotionPatrol || shooter.motion == kMotionTurretSweep) {
        const float len = std::sqrt(tx * tx + ty * ty);
        if (len < 1e-5f) return true;
        const float fx = -std::sin(src.yawRad);
        const float fy =  std::cos(src.yawRad);
        const float cosAng = (tx * fx + ty * fy) / len;
        const float minCos = (shooter.motion == kMotionTurretSweep) ? kTurretFireConeCos : kRigidFireConeCos;
        return cosAng >= minCos;
    }
    return true;
}

inline void EvaluateTracer(const DioramaSpec &d, const TracerSpec &tr, float simTime, TracerSegment *out) {
    if (!out) return;
    *out = TracerSegment{};
    out->colour = tr.colour;
    out->style = tr.style;
    out->arcHeight = tr.arcHeight;
    if (tr.fromUnit >= d.unitCount || tr.toUnit >= d.unitCount || !(tr.periodSec > 0.1f)) return;

    const float shifted = simTime + tr.phaseSec;
    const float cycleIdx = std::floor(shifted / tr.periodSec);
    const float cyc = shifted - cycleIdx * tr.periodSec;
    const float u = cyc / tr.periodSec; // strictly in [0, 1)
    out->cycleU = u;

    const UnitSpec &uSrc = d.units[tr.fromUnit];
    const UnitSpec &uDst = d.units[tr.toUnit];

    if (tr.style == kTracerBeam) {
        UnitPose src = {}, dst = {};
        EvaluateUnitPose(d, tr.fromUnit, simTime, &src);
        EvaluateUnitPose(d, tr.toUnit, simTime, &dst);
        const float dstZ = UnitMuzzleZ(uDst, dst);
        if (!RigidShooterWithinFireCone(uSrc, src, dst.dx, dst.dy, dstZ)) return;

        out->srcX = src.dx; out->srcY = src.dy; out->srcZ = UnitMuzzleZ(uSrc, src);
        out->dstX = dst.dx; out->dstY = dst.dy; out->dstZ = dstZ;

        // Sustained luminous beam lance fires across [0.08, 0.72]; head reaches target at u = 0.20.
        if (u >= 0.08f && u <= 0.72f) {
            const float head = u < 0.20f ? (u - 0.08f) / 0.12f : 1.0f;
            out->sTail = 0.0f;
            out->sHead = head;
            SampleTracerCurve(*out, 0.0f, &out->ax, &out->ay, &out->az);
            SampleTracerCurve(*out, head, &out->bx, &out->by, &out->bz);
            out->active = true;
        }
        // Impact flash strictly AFTER beam head reaches target (u >= 0.20).
        if (u >= 0.20f && u <= 0.86f) {
            const float f = u <= 0.70f ? 0.85f : (1.0f - (u - 0.70f) / 0.16f) * 0.85f;
            out->impactX = out->dstX;
            out->impactY = out->dstY;
            out->impactZ = out->dstZ;
            out->impactAlpha = Clamp01F(f);
        }
        if (u >= 0.62f && u <= 0.98f) {
            const float st = (u - 0.62f) / 0.36f;
            out->impactX = out->dstX;
            out->impactY = out->dstY;
            out->impactZ = out->dstZ;
            out->smokeAlpha = (1.0f - st) * 0.50f;
            out->smokeRise = 0.025f + 0.12f * st;
        }
        return;
    }

    // Lock projectile origin at cycle launch time and lead target to exact arrival time (u = 0.72)
    // so bolts between moving aircraft travel cleanly without slewing sideways mid-flight!
    const float tLaunch = cycleIdx * tr.periodSec - tr.phaseSec;
    const float tArrive = tLaunch + 0.72f * tr.periodSec;
    UnitPose src = {}, dst = {};
    EvaluateUnitPose(d, tr.fromUnit, tLaunch, &src);
    EvaluateUnitPose(d, tr.toUnit, tArrive, &dst);

    const float dstZ = UnitMuzzleZ(uDst, dst);
    if (!RigidShooterWithinFireCone(uSrc, src, dst.dx, dst.dy, dstZ)) return;

    out->srcX = src.dx; out->srcY = src.dy; out->srcZ = UnitMuzzleZ(uSrc, src);
    out->dstX = dst.dx; out->dstY = dst.dy; out->dstZ = dstZ;

    // Projectile / salvo / artillery flight occupies u in [0.00, 0.72]; impact strictly u >= 0.72!
    if (u <= 0.72f) {
        const float head = u / 0.72f;
        const float segLen = (tr.style == kTracerArtillery) ? 0.26f : 0.24f;
        const float tail = head > segLen ? (head - segLen) : 0.0f;
        out->sTail = tail;
        out->sHead = head;
        SampleTracerCurve(*out, tail, &out->ax, &out->ay, &out->az);
        SampleTracerCurve(*out, head, &out->bx, &out->by, &out->bz);
        out->active = true;
    }
    if (u >= 0.72f && u <= 0.94f) {
        const float f = 1.0f - (u - 0.72f) / 0.22f;
        out->impactX = out->dstX;
        out->impactY = out->dstY;
        out->impactZ = out->dstZ;
        out->impactAlpha = Clamp01F(f);
    }
    if (u >= 0.74f && u <= 0.99f) {
        const float st = (u - 0.74f) / 0.25f;
        out->impactX = out->dstX;
        out->impactY = out->dstY;
        out->impactZ = out->dstZ;
        out->smokeAlpha = (1.0f - st) * (tr.style == kTracerArtillery ? 0.80f : 0.55f);
        out->smokeRise = 0.025f + 0.13f * st;
    }
}

struct DioramaState {
    double simTime[kDioramaCount];
    bool paused[kDioramaCount];
    bool initialized;
    bool fireHeld;
    bool fireCaptured;
    int hoveredIndex;
};

inline void Reset(DioramaState *s) {
    if (!s) return;
    for (unsigned i = 0; i < kDioramaCount; ++i) {
        s->simTime[i] = double(i) * 1.7;
        s->paused[i] = false;
    }
    s->initialized = true;
    s->fireHeld = false;
    s->fireCaptured = false;
    s->hoveredIndex = -1;
}

inline void Step(DioramaState *s, float dtSeconds, bool gamePaused) {
    if (!s || !s->initialized || gamePaused || !(dtSeconds > 0.0f)) return;
    const float dt = dtSeconds > 0.25f ? 0.25f : dtSeconds;
    for (unsigned i = 0; i < kDioramaCount; ++i) {
        if (!s->paused[i]) s->simTime[i] += double(dt);
    }
}

inline void TogglePause(DioramaState *s, int index) {
    if (!s || !s->initialized || index < 0 || static_cast<unsigned>(index) >= kDioramaCount) return;
    s->paused[index] = !s->paused[index];
}

// Exact 3D position of the interactive bevelled status jewel atop diorama index's curator lectern.
inline void StudPosition(unsigned index, float *x, float *y, float *z) {
    const unsigned i = index < kDioramaCount ? index : 0u;
    const DioramaSpec &d = kDioramas[i];
    const float dist = kTableRadius + 0.14f;
    const float ct = std::cos(kLecternTiltRad);
    const float st = std::sin(kLecternTiltRad);
    // Offset along studDir from lectern centre: st*kLecternJewelDu + ct*kLecternJewelDf == 0.000m!
    const float radialDelta = st * kLecternJewelDu + ct * kLecternJewelDf;
    const float jewelZ = kLecternDeskH + ct * kLecternJewelDu - st * kLecternJewelDf;
    if (x) *x = d.localX + d.studDirX * (dist + radialDelta);
    if (y) *y = d.localY + d.studDirY * (dist + radialDelta);
    if (z) *z = jewelZ;
}

inline int PickStud(float eyeX, float eyeY, float eyeZ,
                    float aimX, float aimY, float aimZ,
                    CeMuseumTour::Wing currentWing) {
    if (currentWing != CeMuseumTour::kWingAtrium) return -1;
    const float alen = std::sqrt(aimX * aimX + aimY * aimY + aimZ * aimZ);
    if (!(alen > 1e-5f)) return -1;
    const float ux = aimX / alen, uy = aimY / alen, uz = aimZ / alen;
    int best = -1;
    float bestT = 1e9f;
    for (unsigned i = 0; i < kDioramaCount; ++i) {
        float sx = 0.0f, sy = 0.0f, sz = 0.0f;
        StudPosition(i, &sx, &sy, &sz);
        const float vx = sx - eyeX, vy = sy - eyeY, vz = sz - eyeZ;
        const float t = vx * ux + vy * uy + vz * uz;
        if (t <= 0.15f || t > kStudMaxRange) continue;
        const float cx = eyeX + t * ux - sx;
        const float cy = eyeY + t * uy - sy;
        const float cz = eyeZ + t * uz - sz;
        if (cx * cx + cy * cy + cz * cz <= kStudRadius * kStudRadius && t < bestT) {
            bestT = t;
            best = static_cast<int>(i);
        }
    }
    return best;
}

inline int FocusDiorama(float visitorX, float visitorY, float forwardX, float forwardY,
                        CeMuseumTour::Wing currentWing) {
    if (currentWing != CeMuseumTour::kWingAtrium) return -1;
    const float flen = std::sqrt(forwardX * forwardX + forwardY * forwardY);
    if (!(flen > 1e-5f)) return -1;
    const float fx = forwardX / flen, fy = forwardY / flen;
    int best = -1;
    float bestScore = -1.0f;
    for (unsigned i = 0; i < kDioramaCount; ++i) {
        const DioramaSpec &d = kDioramas[i];
        const float dx = d.localX - visitorX, dy = d.localY - visitorY;
        const float dist = std::sqrt(dx * dx + dy * dy);
        if (dist < 0.25f || dist > kFocusMaxRange) continue;
        const float cosA = (dx * fx + dy * fy) / dist;
        if (cosA < 0.82f) continue;
        const float score = cosA - 0.015f * dist;
        if (score > bestScore) {
            bestScore = score;
            best = static_cast<int>(i);
        }
    }
    return best;
}

// Runtime adapter functions implemented in ce_museum_diorama.cpp.
void RuntimeInit();
void RuntimeShutdown();
void RuntimeUpdate(CeMuseumTour::Wing wing, float dtSeconds, bool paused,
                   float eyeX, float eyeY, float eyeZ,
                   float aimX, float aimY, float aimZ);
bool RuntimeHandleFire(bool release, float value);
bool RuntimeIsAimingControl();
bool RuntimeCue(float visitorX, float visitorY, float fwdX, float fwdY,
                CeMuseumTour::Wing wing,
                char *title, unsigned titleCap,
                char *line, unsigned lineCap,
                char *note, unsigned noteCap);
void RuntimeDraw(float floorZ, bool ownStateBlock = true);

} // namespace CeMuseumDiorama

#endif
