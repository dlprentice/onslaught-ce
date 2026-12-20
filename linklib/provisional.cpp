// linklib/provisional.cpp: link-only layout stand-in (no game code or behavioral symbols).
// All former behavioral stand-ins have been resolved into src/:
//   - gNoMeshPartOptimise -> CLIPARAMS.mNoMeshPartReduction in src/mesh.cpp
//   - SYSTEM (00896ca4)   -> src/PCSystem.cpp (exact retail .bss slot between pcsoundmanager.obj and Credits.obj)
//   - CWeapon::GetReadiness -> src/weapon.cpp (unreferenced in retail; dropped by /OPT:REF)
//
// STAND-IN (link-layout): retail's 1608 unreferenced .bss bytes at the end of the link; no code in the specimen
// addresses them (an end-stage layout concession, sized from tools/alignedeq.py --data-events so .rsrc aligns).
char gLinkBss_provisional[1608] = { 0 };
