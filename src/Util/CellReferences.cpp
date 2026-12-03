#include "Util/CellReferences.h"
#include "Util/VerifiedNative.h"

namespace Util::detail
{
    bool WalkLoadedCellReferences(RE::TESObjectCELL* cell, CellReferenceVisitor& visitor)
    {
        // 1.16.244 engine walker: lock +0x118, references +0x80, callback
        // vtable slot 2, continue == 1. Some CommonLib mirrors still compile
        // references at +0x88 / lock +0x128; their inline ForEachReference
        // dereferences an unrelated null pointer on QASmoke's first frame.
        // Provenance: OSF RE world.cell_references (2026-07-01), reconfirmed
        // against the installed executable during the helmet acceptance run.
        using Walker = void (*)(RE::TESObjectCELL*, CellReferenceVisitor*, std::uint8_t);
        static const REL::Relocation<Walker> walker{ REL::ID(63054) };
        static const bool supported = VerifiedNative("loaded cell reference walker", walker.address(), 0xB1E190,
            { 0x48,0x89,0x5C,0x24,0x10,0x55,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57 });
        if (!cell || !supported) return false;
        walker(cell, &visitor, 0);
        return true;
    }
}
