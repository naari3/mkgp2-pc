# Where MWCC puts the vtable pointer

MWCC (GC/1.3.2, measured) puts the vtable pointer where the first `virtual`
is declared among the data members: `struct { int a; virtual void f(); int
b; }` has it at +4 and `b` at +8; with the virtual first it is at +0; in a
class with a non-polymorphic base it comes after the base and the members
declared before the first virtual. The Itanium ABI always puts it at +0 (and
moves a non-polymorphic base behind it).

The port's IR pass (`port/tools/mwcc_cxx_abi.py`) does not correct this. C++
code that uses such a class through its definition agrees with itself on the
host; a function that reads the same objects through a private struct with
MWCC's offsets does not (`census.md` section 33). `python3
port/tools/vptr_layout_census.py build/pc-census/mkgp2-nogfx` lists the
classes concerned in the current build.

(Until 2026-12-31 this page held the list of 2026-11-10, taken from the text
of mkgp2-decomp `d0d86cd`, and the units that did not compile then. Upstream
has rewritten those classes since, and all of the units compile.)
