#include "Integration/GeometryModelFade.h"

#include "Util/SceneGraphRead.h"
#include "Util/ModuleImage.h"

namespace SuitProtocol
{
    namespace
    {
        namespace Read = OSF::RE::GraphRead;

        constexpr std::uint32_t kInvalid = GeometryModelFade::kInvalidHandle;
        // 1.16.244 layouts; see OSF RE module rendering.hair_model_fade.
        constexpr std::uintptr_t kNiAVObjectParent = 0x38;
        constexpr std::uintptr_t kNiAVObjectFlags = 0x118;
        constexpr std::uint64_t kFadeNodeFlag = 1ULL << 14;
        constexpr std::uintptr_t kFadeNodeModelHandle = 0x188;          // BSFadeNode: Model handle
        constexpr std::uintptr_t kGeometryRendererHandle = 0x1F0;       // BSGeometry: Geometry handle
        constexpr std::uintptr_t kGeometryForeignKeysColumn = 0xE8;     // Geometry: u64 {Model, other}
        constexpr std::uintptr_t kGeometrySceneBindingColumn = 0x108;   // Geometry: u32 scene binding
        constexpr std::uintptr_t kModelForceFadeColumn = 0x100;         // Model: float, default 1
        constexpr std::uintptr_t kColumnRowIndex = 0x2C8;               // u32 row per handle index, 0 = default
        constexpr std::uintptr_t kColumnRowData = 0x3C8;
        constexpr std::uint32_t kModelCapacity = 0x40000;
        constexpr std::uint32_t kGeometryCapacity = 0xCBF00;
        constexpr std::uint32_t kUnboundScene = 0xFFFF0000;             // {0, 0, 0xFFFF}

        struct Native
        {
            std::uintptr_t modelStorage{}, geometryStorage{};
            std::uintptr_t modelVtable{}, geometryVtable{}, bsGeometryVtable{};
            std::uintptr_t allocateModel{}, releaseModel{}, setForeignKeys{}, setForceFade{};
            std::uintptr_t unbindGeometry{}, bindGeometry{}, returnThis{};
            bool ready{};
        };

        const Native& Resolve()
        {
            static const Native native = [] {
                Native n;
                const auto resolve = [](std::uint64_t id) { return REL::Relocation<std::uintptr_t>{ REL::ID(id) }.address(); };
                n.modelStorage = resolve(837386);     // StorageTable::Model storage pointer
                n.geometryStorage = resolve(837371);  // StorageTable::Geometry storage pointer
                n.modelVtable = resolve(403384);      // StorageData<Model::Storage>::vftable
                n.geometryVtable = resolve(404136);   // StorageData<Geometry::Storage>::vftable
                n.bsGeometryVtable = resolve(498008); // BSGeometry::vftable
                n.allocateModel = resolve(52361);     // bool(uint32* handle)
                n.releaseModel = resolve(52360);      // void(uint32* handle), generation checked
                n.setForeignKeys = resolve(140363);   // void(uint32 geometry, uint64* keys)
                n.setForceFade = resolve(126975);     // void(uint32* model, float* alpha)
                n.unbindGeometry = resolve(40550);    // void(uint32* geometry): remove scene binding
                n.bindGeometry = resolve(147312);     // void(uint8[4]* binding, uint32* geometry)
                n.returnThis = resolve(37610);        // BSFadeNode vslot 7 GetAsFadeNode
                // Exact 1.16.244 fence: these layouts are not version independent.
                const auto base = Util::GetStarfieldBase();
                const auto prefix = [](std::uintptr_t fn, std::initializer_list<std::uint8_t> bytes) {
                    if (!Util::IsReadableRange(fn, bytes.size())) return false;
                    return std::equal(bytes.begin(), bytes.end(), reinterpret_cast<const std::uint8_t*>(fn));
                };
                n.ready = base != 0 &&
                    n.modelStorage == base + 0x59750F0 && n.geometryStorage == base + 0x5975078 &&
                    n.modelVtable == base + 0x4B43FA8 && n.geometryVtable == base + 0x4B46C20 &&
                    n.bsGeometryVtable == base + 0x4EF0380 &&
                    n.allocateModel == base + 0x7C85C0 && n.releaseModel == base + 0x7C8570 &&
                    n.setForeignKeys == base + 0x2919FC0 && n.setForceFade == base + 0x241CCF0 &&
                    n.unbindGeometry == base + 0x3F8410 && n.bindGeometry == base + 0x2BDBF20 &&
                    n.returnThis == base + 0x3373A0 &&
                    prefix(n.allocateModel, { 0x48,0x89,0x5C,0x24,0x18,0x48,0x89,0x6C,0x24,0x20,0x56,0x57,0x41,0x54,0x41,0x56 }) &&
                    prefix(n.releaseModel, { 0x48,0x83,0xEC,0x28,0x4C,0x8B,0xC1,0x4C,0x8B,0x0D }) &&
                    prefix(n.setForeignKeys, { 0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x6C,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x48 }) &&
                    prefix(n.setForceFade, { 0x48,0x89,0x5C,0x24,0x10,0x48,0x89,0x6C,0x24,0x18,0x48,0x89,0x74,0x24,0x20,0x57 }) &&
                    prefix(n.unbindGeometry, { 0x48,0x89,0x5C,0x24,0x20,0x57,0x41,0x56,0x41,0x57,0x48,0x83,0xEC,0x20,0x48,0x8B }) &&
                    prefix(n.bindGeometry, { 0x48,0x83,0xEC,0x38,0x44,0x0F,0xB6,0x09,0x4C,0x8B,0xC1,0x45,0x84,0xC9 }) &&
                    prefix(n.returnThis, { 0x48,0x8B,0xC1,0xC3 });
                REX::INFO("[GeometryFade] renderer model fade contract {}", n.ready ? "verified" : "REJECTED");
                return n;
            }();
            return native;
        }

        // Storage objects belong to the renderer; validate their type on use.
        bool Storage(std::uintptr_t global, std::uintptr_t expectedVtable, std::uintptr_t& storage)
        {
            std::uintptr_t vtable{};
            return Read::Pointer(global, storage) && storage && Read::Pointer(storage, vtable) && vtable == expectedVtable;
        }

        bool Row(std::uintptr_t storage, std::uintptr_t columnOffset, std::uint32_t handle, std::uint32_t capacity, std::uintptr_t& data,
            std::uint32_t& row)
        {
            const auto index = handle & kInvalid;
            std::uintptr_t column{}, rows{};
            return index < capacity &&
                Read::Pointer(storage + columnOffset, column) && column &&
                Read::Pointer(column + kColumnRowIndex, rows) && rows &&
                Read::Pointer(column + kColumnRowData, data) && data &&
                Read::U32(rows + static_cast<std::uintptr_t>(index) * 4, row);
        }

        bool ReadGeometryU32(std::uint32_t geometry, std::uintptr_t column, std::uint32_t stride, std::uint32_t offset, std::uint32_t& value)
        {
            const auto& n = Resolve();
            std::uintptr_t storage{}, data{};
            std::uint32_t row{};
            return Storage(n.geometryStorage, n.geometryVtable, storage) &&
                Row(storage, column, geometry, kGeometryCapacity, data, row) &&
                Read::U32(data + static_cast<std::uintptr_t>(row) * stride + offset, value);
        }

        bool ReadForeignKeys(std::uint32_t geometry, std::uint64_t& keys)
        {
            const auto& n = Resolve();
            std::uintptr_t storage{}, data{};
            std::uint32_t row{};
            std::uint32_t low{}, high{};
            if (!Storage(n.geometryStorage, n.geometryVtable, storage) ||
                !Row(storage, kGeometryForeignKeysColumn, geometry, kGeometryCapacity, data, row)) return false;
            const auto address = data + static_cast<std::uintptr_t>(row) * 8;
            if (!Read::U32(address, low) || !Read::U32(address + 4, high)) return false;
            keys = (static_cast<std::uint64_t>(high) << 32) | low;
            return true;
        }

        bool GeometryHandle(RE::NiAVObject* object, std::uint32_t& handle)
        {
            const auto address = reinterpret_cast<std::uintptr_t>(object);
            std::uintptr_t vtable{};
            return object && Read::Pointer(address, vtable) && vtable == Resolve().bsGeometryVtable &&
                Read::U32(address + kGeometryRendererHandle, handle) && (handle & kInvalid) != kInvalid;
        }

        // The Model the engine keys this geometry to: the nearest ancestor
        // flagged as a fade node, resolved through GetAsFadeNode as the engine does.
        std::uint32_t OwnerModel(RE::NiAVObject* object)
        {
            auto address = reinterpret_cast<std::uintptr_t>(object);
            for (int depth = 0; address && depth < 64; ++depth) {
                std::uintptr_t flags{}, vtable{}, slot{}, parent{};
                if (!Read::Pointer(address + kNiAVObjectFlags, flags)) return kInvalid;
                if (flags & kFadeNodeFlag) {
                    std::uint32_t handle{};
                    if (!Read::Pointer(address, vtable) || !Read::Pointer(vtable + 0x38, slot) ||
                        slot != Resolve().returnThis || !Read::U32(address + kFadeNodeModelHandle, handle)) return kInvalid;
                    return handle;
                }
                if (!Read::Pointer(address + kNiAVObjectParent, parent)) return kInvalid;
                address = parent;
            }
            return kInvalid;
        }

        void SetForeignKeys(std::uint32_t geometry, std::uint64_t keys)
        {
            reinterpret_cast<void (*)(std::uint32_t, std::uint64_t*)>(Resolve().setForeignKeys)(geometry, &keys);
        }

        void SetForceFade(std::uint32_t model, float alpha)
        {
            reinterpret_cast<void (*)(std::uint32_t*, float*)>(Resolve().setForceFade)(&model, &alpha);
        }

        // The renderer reads ForeignKeys into its registration only when the
        // scene binding changes: remove and restore the same binding.
        bool Reregister(std::uint32_t geometry)
        {
            std::uint32_t binding{};
            if (!ReadGeometryU32(geometry, kGeometrySceneBindingColumn, 4, 0, binding) || binding == kUnboundScene) return false;
            const auto& n = Resolve();
            // Both natives take the handle by pointer; pass each a fresh copy.
            auto handle = geometry;
            reinterpret_cast<void (*)(std::uint32_t*)>(n.unbindGeometry)(&handle);
            handle = geometry;
            reinterpret_cast<void (*)(std::uint32_t*, std::uint32_t*)>(n.bindGeometry)(&binding, &handle);
            return true;
        }
    }

    bool GeometryModelFade::Supported()
    {
        return Resolve().ready;
    }

    bool GeometryModelFade::EnsureModel()
    {
        if (m_model != kInvalid) return true;
        const auto& n = Resolve();
        std::uintptr_t storage{};
        if (!n.ready || !Storage(n.modelStorage, n.modelVtable, storage)) return false;
        std::uint32_t handle = kInvalid;
        if (!reinterpret_cast<bool (*)(std::uint32_t*)>(n.allocateModel)(&handle) || (handle & kInvalid) == kInvalid) {
            REX::WARN("[GeometryFade] renderer Model allocation failed");
            return false;
        }
        m_model = handle;
        m_alpha = 1.0F;
        m_reportedBind = false;
        REX::INFO("[GeometryFade] allocated private renderer Model {:08X}", m_model);
        return true;
    }

    bool GeometryModelFade::Apply(const RE::NiPointer<RE::NiAVObject>& object, float opacity)
    {
        if (!object || !std::isfinite(opacity) || !Supported()) return false;
        std::uint32_t geometry{};
        std::uint64_t keys{};
        if (!GeometryHandle(object.get(), geometry) || !ReadForeignKeys(geometry, keys) || !EnsureModel()) return false;
        // A newly drawn prop can receive its first scene binding after this tick.
        // Set the Model opacity before any geometry begins rendering with it.
        const float alpha = std::clamp(opacity, 0.0F, 1.0F);
        if (alpha != m_alpha) {
            SetForceFade(m_model, alpha);
            m_alpha = alpha;
        }
        auto found = std::ranges::find(m_entries, object, &Entry::object);
        if (found == m_entries.end()) found = m_entries.insert(found, Entry{ .object = object, .originalKeys = keys });
        found->geometry = geometry;
        if (static_cast<std::uint32_t>(keys) != m_model) {
            // Not ours (first bind, or the engine re-keyed it): remember its Model.
            found->originalKeys = keys;
            SetForeignKeys(geometry, (keys & 0xFFFFFFFF00000000ULL) | m_model);
            std::uint64_t after{};
            const bool bound = ReadForeignKeys(geometry, after) && static_cast<std::uint32_t>(after) == m_model;
            const bool registered = bound && Reregister(geometry);
            if (!m_reportedBind || !registered) {
                REX::INFO("[GeometryFade] '{}' geometry {:08X} keys {:016X} -> {:016X} ({})", object->name.c_str(), geometry, keys, after,
                    registered ? "bound and re-registered" : bound ? "bound, NOT re-registered" : "REJECTED");
                m_reportedBind = true;
            }
            if (!registered) return false;
        }
        return true;
    }

    void GeometryModelFade::Restore()
    {
        for (const auto& entry : m_entries) {
            std::uint32_t geometry{};
            std::uint64_t keys{};
            if (m_model == kInvalid || !GeometryHandle(entry.object.get(), geometry) ||
                geometry != entry.geometry || !ReadForeignKeys(geometry, keys) ||
                static_cast<std::uint32_t>(keys) != m_model) continue; // The engine already owns these keys.
            const auto owner = OwnerModel(entry.object.get());
            const auto target = owner != kInvalid ? owner : static_cast<std::uint32_t>(entry.originalKeys);
            SetForeignKeys(geometry, (keys & 0xFFFFFFFF00000000ULL) | target);
            const bool registered = Reregister(geometry);
            REX::INFO("[GeometryFade] '{}' geometry {:08X} restored to Model {:08X}{}{}",
                entry.object->name.c_str(), geometry, target, owner == kInvalid ? " (saved original)" : "",
                registered ? "" : " (scene binding unchanged)");
        }
        Discard();
    }

    void GeometryModelFade::Discard()
    {
        m_entries.clear();
        if (m_model == kInvalid) return;
        // Renderer storage outlives worlds: clear our row, then free it.
        SetForceFade(m_model, 1.0F);
        std::uint32_t handle = m_model;
        reinterpret_cast<void (*)(std::uint32_t*)>(Resolve().releaseModel)(&handle);
        REX::INFO("[GeometryFade] released private renderer Model {:08X}", m_model);
        m_model = kInvalid;
        m_alpha = 1.0F;
    }

}
