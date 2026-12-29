# C++ classes the port build gets wrong today

Input for the upstream pilot of `cxx_abi_decision.md`. Lists are from
mkgp2-decomp `d0d86cd` (2026-11-10).

## Vtable pointer not at the host compiler's position

MWCC (GC/1.3.2, measured) puts the vtable pointer where the first `virtual`
is declared among the data members: `struct { int a; virtual void f(); int
b; }` has it at +4 and `b` at +8; with the virtual first it is at +0; in a
class with a non-polymorphic base it comes after the base and the members
declared before the first virtual. The Itanium ABI always puts it at +0 (and
moves a non-polymorphic base behind it). The port's IR pass does not and
will not correct this; these classes need a host-neutral definition
upstream.

Classes without a base that declare a data member before their first
virtual function (found by a text scan of `src` and `include`; the member
shown is the first one):

| file | class | first member |
| --- | --- | --- |
| `src/game/clCSPartsTARanking.cpp`, `include/game/CSParts.h`, `include/game/clCSSceneAccoladeTA_types.h` | `clCSPartsInerface` | `int obj` |
| `src/game/mapeffect/clKPChara.cpp` | `PropNode` | `PropNode *next` |
| `src/game/mapeffect/clKPChara.cpp` | `CoursePropNode` | `CoursePropNode *next` |
| `src/game/mapobject/mapobject.cpp` | `Obj` | `Obj *next` |
| `src/game/mapobject/mapobject.cpp`, `include/game/mapobject/mapobject.h`, `mapobject17b_private.h` | `clModel` | `clModel *next` |
| `include/game/types/clCSPartsContPlayerBT.h` | `clCSPartsContPlayerBT` (was the `SyncWaiter` view) | `char pad00[0x14]` |
| `src/game/clResultType00.cpp` | `HudThunkABase0` | `int a` |
| `src/game/clResultType01.cpp` | `HudThunkBBase0` | `int a` |
| `src/game/clResultType02.cpp` | `RaceHudRootBase0` | `int a` |
| `src/game/clEnemyThink.cpp` | `AIBase0` | `int a, b` |
| `src/game/clResultInterface.cpp` | `RankDispBase0` | `int a` |
| `src/game/clMnSystem.cpp` | `RaceSetupBase0` | `char pad4[0x5c - 4]` |

The `*Base0` classes are the first bases of two-base classes whose only
purpose is to make MWCC emit this-adjusting thunks.

Not scanned yet: classes with a base where the base is not polymorphic and
the derived class introduces the first virtual (the scan counts 215 classes
with a base and a member before the first virtual, almost all of which have
a polymorphic base and are fine).

## Classes on the path of the first frames

Not listed by class yet. The units that ran in the bring-up executable up to
the menu scene and its first transition are the boot sequence
(`BootDispatcher.cpp`, `BootCheckManager.cpp`), the flow dispatcher (`FlowDispatcher.cpp`,
`clJobRunner.cpp`, `clFlow.cpp` with `clFlow::Update`), the input
objects (`clInputJAMMA.cpp`, the `clInputJAMMA` vtable) and the scene table
`lbl_8049A734`. The first transition out of the menu constructs
`clFlowCard` (`src/game/clFlowCard.cpp`), which does not compile in the
port yet because it uses `std::vector` from the MSL C++ headers.

## Units that need the MSL C++ library

`<vector>`: `clFlowCard.cpp`. `<list>`: `clMnTaskInterface.cpp`,
`clCTaskManager.cpp`. `<deque>`: `clEnemyHitPosture.cpp` (three units then). (`clFlowGpPlease.cpp` fails for another reason: a size
check in `GpPleaseInitPrivate.h`.) The headers are fetched, not committed
(`tools/fetch_msl.py`), and do not compile with clang as they are.

## Base class tail padding

The Itanium ABI places the first member of a derived class inside the tail
padding of a base that is not a POD; MWCC starts after the full size of the
base. Found through `GpLabelSizeCheck` in
`include/game/GpPleaseInitPrivate.h:98` (`GpLabelPanel`, 0x94 bytes under
MWCC). No list of affected classes yet; candidates are derived classes whose
base ends in padding (a base whose last member is narrower than its
alignment). A member or attribute that fills the base to its full size keeps
both compilers in step.

