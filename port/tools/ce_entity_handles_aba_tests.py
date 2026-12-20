#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Compiled C++ behavioral tests for CeEntityHandleLookup ABA generation-tag protection.

Compiles the real port/game/ce_entity_handles.cpp against minimal world/thing/unit/squad
host doubles under AddressSanitizer + UndefinedBehaviorSanitizer and verifies:
  1. Live entity handle resolution to exact pointer.
  2. Dying-unit handle lookup preservation during unit_destroyed hooks before final unregistration.
  3. Post-unregistration handle invalidation (nullptr / kCeEntityHandleInvalid).
  4. Classic placement-new ABA protection at the exact same address (tracked & untracked).
  5. Dangling-pointer safety (no dereference of freed pointers) and deterministic rapid recycle
     plus level-reset generation behavior.
"""
from __future__ import annotations

import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
ENTITY_HANDLES_CPP = ROOT / "port/game/ce_entity_handles.cpp"
DRIVER_CPP = ROOT / "port/tools/tests/ce_entity_handles_aba_driver.cpp"
GAME_DIR = ROOT / "port/game"

COMMON_H = """#ifndef COMMON_H
#define COMMON_H
#include <algorithm>
#include <cstdint>
#include <vector>

static constexpr unsigned long THING_TYPE_THING            = 0x00000001ul;
static constexpr unsigned long THING_TYPE_BATTLE_ENGINE    = 0x00000008ul;
static constexpr unsigned long THING_TYPE_UNIT             = 0x00000010ul;
static constexpr unsigned long THING_TYPE_GROUND_UNIT      = 0x00000200ul;
static constexpr unsigned long THING_TYPE_AIR_UNIT         = 0x00000400ul;
static constexpr unsigned long THING_TYPE_MECH             = 0x00000800ul;
static constexpr unsigned long THING_TYPE_VEHICLE          = 0x00020000ul;
static constexpr unsigned long THING_TYPE_COMPONENT        = 0x00080000ul;
static constexpr unsigned long THING_TYPE_CAN_BE_WALKED_ON = 0x00100000ul;
static constexpr unsigned long THING_TYPE_CAN_DESTROY_TREES = 0x00200000ul;
static constexpr unsigned long THING_TYPE_SQUAD            = 0x20000000ul;

template <typename T>
class SPtrSet {
    std::vector<T*> items_;
public:
    void Add(T* p) {
        if (!p) return;
        if (std::find(items_.begin(), items_.end(), p) == items_.end()) items_.push_back(p);
    }
    void Remove(T* p) {
        items_.erase(std::remove(items_.begin(), items_.end(), p), items_.end());
    }
    void Clear() { items_.clear(); }
    const std::vector<T*>& Items() const { return items_; }
};

template <typename T>
class ListIterator {
    const std::vector<T*>* vec_;
    size_t idx_;
public:
    explicit ListIterator(const SPtrSet<T>* set) : vec_(set ? &set->Items() : nullptr), idx_(0) {}
    T* First() {
        idx_ = 0;
        return (vec_ && idx_ < vec_->size()) ? (*vec_)[idx_] : nullptr;
    }
    T* Next() {
        if (!vec_) return nullptr;
        ++idx_;
        return (idx_ < vec_->size()) ? (*vec_)[idx_] : nullptr;
    }
};

class CInitThing {};
#endif
"""

THING_H = """#ifndef THING_H
#define THING_H
#include "common.h"

class CThing {
    unsigned long type_;
    short number_;
    bool dying_;
    bool shuttingDown_;
public:
    CThing(unsigned long type, short number)
        : type_(type), number_(number), dying_(false), shuttingDown_(false) {}
    virtual ~CThing() = default;
    unsigned long& GetThingType() { return type_; }
    unsigned long GetThingType() const { return type_; }
    short GetThingNumber() const { return number_; }
    bool IsDying() const { return dying_; }
    bool IsShuttingDown() const { return shuttingDown_; }
    void SetDying(bool v) { dying_ = v; }
    void SetShuttingDown(bool v) { shuttingDown_ = v; }
};
#endif
"""

UNIT_H = """#ifndef UNIT_H
#define UNIT_H
#include "thing.h"

class CUnit : public CThing {
    float life_;
public:
    CUnit(unsigned long type, short number, float life)
        : CThing(type, number), life_(life) {}
    float GetLife() const { return life_; }
    void SetLife(float v) { life_ = v; }
};
#endif
"""

SQUAD_H = """#ifndef SQUAD_H
#define SQUAD_H
#include "thing.h"

class CSquad : public CThing {
public:
    CSquad(unsigned long type, short number) : CThing(type, number) {}
};
#endif
"""

WORLD_H = """#ifndef WORLD_H
#define WORLD_H
#include "common.h"

class CThing;
class CSquad;

class CWorld {
    SPtrSet<CThing> things_;
    SPtrSet<CSquad> squads_;
public:
    SPtrSet<CThing>& GetThingNB() { return things_; }
    SPtrSet<CSquad>& GetSquadNB() { return squads_; }
    void Clear() {
        things_.Clear();
        squads_.Clear();
    }
};

extern CWorld WORLD;
#endif
"""


def find_compiler() -> str:
    for candidate in ("g++", "clang++"):
        path = shutil.which(candidate)
        if path:
            return path
    raise RuntimeError("No C++ compiler (clang++ or g++) found in PATH")


class CeEntityHandlesAbaTests(unittest.TestCase):
    def test_entity_handle_lookup_aba_and_unit_destroyed_lifecycle(self) -> None:
        compiler = find_compiler()
        with tempfile.TemporaryDirectory(prefix="ce_entity_aba_") as td:
            tmp = Path(td)
            stubs = tmp / "stubs"
            stubs.mkdir()
            (stubs / "common.h").write_text(COMMON_H, encoding="utf-8")
            (stubs / "thing.h").write_text(THING_H, encoding="utf-8")
            (stubs / "unit.h").write_text(UNIT_H, encoding="utf-8")
            (stubs / "squad.h").write_text(SQUAD_H, encoding="utf-8")
            (stubs / "world.h").write_text(WORLD_H, encoding="utf-8")

            exe = tmp / "ce_entity_handles_aba_driver"
            cmd = [
                compiler,
                "-std=c++17",
                "-O1",
                "-g",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-DCE_VERSION=1",
                "-fsanitize=address,undefined",
                "-fno-omit-frame-pointer",
                f"-I{stubs}",
                f"-I{GAME_DIR}",
                str(ENTITY_HANDLES_CPP),
                str(DRIVER_CPP),
                "-o",
                str(exe),
            ]
            built = subprocess.run(cmd, capture_output=True, text=True, timeout=120)
            self.assertEqual(
                built.returncode,
                0,
                f"compile failed:\nSTDOUT:\n{built.stdout}\nSTDERR:\n{built.stderr}",
            )
            ran = subprocess.run([str(exe)], capture_output=True, text=True, timeout=60)
            self.assertEqual(
                ran.returncode,
                0,
                f"driver failed:\nSTDOUT:\n{ran.stdout}\nSTDERR:\n{ran.stderr}",
            )
            self.assertIn("ALL_CE_ENTITY_HANDLES_ABA_CHECKS_PASSED", ran.stdout)


if __name__ == "__main__":
    unittest.main(verbosity=2)
