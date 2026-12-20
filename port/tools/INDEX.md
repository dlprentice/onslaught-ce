# `port/tools/` Directory Index

Quick map of the scripts and test suites under `port/tools/`. (Maintainer-only lab harnesses and bundle-composition scripts live in the maintainers' working source and are omitted from the public Onslaught CE export; see [port/README.md](../README.md).)

## Core Build, Packaging, Signing & Test Infrastructure

- `deps.py` — pinned dependency cache fetch, verify, and build helpers (`deps_tests.py`).
- `package.py` — Linux & Windows release bundle packaging.
- `sign_release.py` / `sign_update_v2.py` — release and `ce-update-v2.json` Ed25519 signing.
- `mods.py` — mod package validation and packing (`mods_tests.py`).
- `test_cc.py` — shared host C++ driver compiler and cached weak-stub archive (`test_cc_tests.py`).
- `run_suites.py` / `suites.tsv` — canonical suite ledger and runner (`run_suites_tests.py`).
- `distro_root.py` / `oldroot.py` / `premirror.py` — build-environment and sysroot helpers.

## Offscreen Runner, Replay, Recording & Diagnostics

- `run.py` / `headless.py` / `isolation.py` — isolated offscreen Linux execution harness.
- `journey.py` — scripted offscreen gameplay journeys (maintainer-only).
- `replay_session.py` / `check_record.py` — session tape replay and recording checks.
- `dump_diff.py` / `shot_diff.py` / `feel_report.py` — per-update dump diffing and frame comparison.
- `winrun.py` / `play.sh` / `record.sh` / `check_tape.sh` — local run and tape helpers.
- `run_ce_project_driver.py` / `run_startup_music_driver.py` / `run_upgraded_profile_driver.py` — game-run drivers (not unit suites).

## Asset & Data Generators

- `gen_ai_pilot_weights.py` — AI pilot weight tables.
- `gen_goodie_rules.py` — goodie rule tables.
- `gen_lore_pack.py` — Grand Museum lore pack generator.
- `generate_museum_textures.py` / `generate_playunit_textures.py` — procedural texture generators.

## Networking, Signaling & ICE Helpers

- `ice_bridge_build.py`, `ice_deps.py`, `ice_flow_integration.py`, `ice_frontend_pair.py`,
  `ice_pilot_courier.py`, `ice_session_build.py`, `ice_windows_native_gate.py`,
  `ice_windows_owned_backend.py`, `package_ice_inputs.py`.
- `signaling_api_contract.py`, `signaling_pair_bindings.py`, `signaling_parcel_crypto.py`,
  `signaling_session_store.py`, `signaling_worker_invitation_export.py`,
  `package_signaling_inputs.py`, `package_signaling_sources.json`.
- `coop_pair_run.py`, `lockstep_active_observer.py`,
  `network_source_extract.py`, `network_source_id.py`,
  `relay_access_policy.py`, `turn_operator_issue.py`.

## Parity, Probe & X87 Analysis Tools

- `probecmp.py`, `objdiff.py`, `typed_objects.py`, `qifist.py`, `x87sites.py`,
  `x87math_oracle.c`, `marker_sweep.py`, `perturbation_sweep.py`, `hit_trace.py`,
  `frame_depth.py`, `decision_census.py`, `known_failing.py`, `quiet_crash.py`,
  `session_caller_admission.py`.

## Test Suites & C/C++ Drivers

- `port/tools/tests/` — all C/C++ host/Windows test drivers, fixtures, and fake headers (including the 29 drivers consolidated from `port/tools/` root).
- `port/tools/*_tests.py` — Python test suites registered in `port/tools/suites.tsv`.
  *(Note: the Python `*_tests.py` entrypoints remain at `port/tools/` root for now because 294 suites resolve `ROOT = Path(__file__).resolve().parents[2]`, 218 reference `port/tools/...` paths, and `tools/export_public*.py` pin 108 `port/tools/*_tests.py` paths; relocating them is deferred to the test-suite consolidation pass.)*
