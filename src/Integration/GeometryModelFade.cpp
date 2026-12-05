#include "Integration/GeometryModelFade.h"

#include "Util/SceneGraphRead.h"
#include "Util/ModuleImage.h"

#include <bit>
#include <cmath>
#include <cstring>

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
        constexpr std::uintptr_t kModelFlagsColumn = 0xF0;              // Model: u16 flags (e.g. 1P 0x1008)
        constexpr std::uintptr_t kModelBoundsColumn = 0x110;            // Model: float[6] center + extent
        constexpr std::uintptr_t kModelSceneBindingColumn = 0x118;      // Model: u32 scene binding
        constexpr std::uintptr_t kModelInvRadiusColumn = 0x120;         // Model: float 1/radius LOD scale
        constexpr std::uintptr_t kColumnRowIndex = 0x2C8;               // u32 row per handle index, 0 = default
        constexpr std::uintptr_t kColumnRowData = 0x3C8;
        constexpr std::uint32_t kModelCapacity = 0x40000;
        constexpr std::uint32_t kGeometryCapacity = 0xCBF00;
        constexpr std::uint32_t kUnboundScene = 0xFFFF0000;             // {0, 0, 0xFFFF}
        constexpr std::uint32_t kOpaqueWhite = 0xFFFFFFFFU;

        // Subset of BSFadeNode read by SetFadeRGBA (ID 126966, only +0x18C) and
        // SyncFadeModel (ID 126961, only +0x118, +0x188, +0x18C, +0x198, +0x1AC,
        // +0x1B4, +0x1BF). Zero-initialized so no other field carries garbage.
        struct alignas(16) FadeNodeProxy
        {
            std::byte bytes[0x1C0]{};

            void WriteU8(std::size_t offset, std::uint8_t value) { std::memcpy(bytes + offset, &value, sizeof(value)); }
            void WriteU32(std::size_t offset, std::uint32_t value) { std::memcpy(bytes + offset, &value, sizeof(value)); }
            void WriteF32(std::size_t offset, float value) { std::memcpy(bytes + offset, &value, sizeof(value)); }
            std::uint32_t ReadU32(std::size_t offset) const
            {
                std::uint32_t value{};
                std::memcpy(&value, bytes + offset, sizeof(value));
                return value;
            }
        };

        struct Native
        {
            std::uintptr_t modelStorage{}, geometryStorage{}, effectStorage{};
            std::uintptr_t modelVtable{}, geometryVtable{}, effectVtable{}, bsGeometryVtable{};
            std::uintptr_t allocateModel{}, releaseModel{}, releaseEffect{};
            std::uintptr_t setForeignKeys{}, setFadeRGBA{}, syncFadeModel{};
            std::uintptr_t setModelBounds{}, setModelFlags{}, setModelSceneBinding{};
            std::uintptr_t unbindGeometry{}, bindGeometry{}, returnThis{};
            bool ready{};
        };

        const Native& Resolve()
        {
            static const Native native = [] {
                Native n;
                const auto resolve = [](std::uint64_t id) { return REL::Relocation<std::uintptr_t>{ REL::ID(id) }.address(); };
                n.modelStorage = resolve(837386);       // StorageTable::Model storage pointer
                n.geometryStorage = resolve(837371);    // StorageTable::Geometry storage pointer
                n.effectStorage = resolve(837398);      // StorageTable::FadeEffect (DAT_145975150) pointer
                n.modelVtable = resolve(403384);        // StorageData<Model::Storage>::vftable
                n.geometryVtable = resolve(404136);     // StorageData<Geometry::Storage>::vftable
                n.effectVtable = resolve(403864);       // StorageData<FadeEffect::Storage>::vftable
                n.bsGeometryVtable = resolve(498008);   // BSGeometry::vftable
                n.allocateModel = resolve(52361);       // bool(uint32* handle)
                n.releaseModel = resolve(52360);        // void(uint32* handle), generation checked
                n.releaseEffect = resolve(52386);       // void(uint32* handle), generation checked
                n.setForeignKeys = resolve(140363);     // void(uint32 geometry, uint64* keys)
                n.setFadeRGBA = resolve(126966);        // void(FadeNodeProxy*, uint32 rgba)
                n.syncFadeModel = resolve(126961);      // void(FadeNodeProxy*), locked Model +0xF8/+0x100/+0x108/+0x120 sync
                n.setModelBounds = resolve(58350);      // void(uint32* model, float[6]* bounds)
                n.setModelFlags = resolve(58351);       // void(uint32* model, uint16* flags)
                n.setModelSceneBinding = resolve(58352);// void(uint32* model, uint32* binding)
                n.unbindGeometry = resolve(40550);      // void(uint32* geometry): remove scene binding
                n.bindGeometry = resolve(147312);       // void(uint8[4]* binding, uint32* geometry)
                n.returnThis = resolve(37610);          // BSFadeNode vslot 7 GetAsFadeNode
                // Exact 1.16.244 fence: these layouts are not version independent.
                const auto base = Util::GetStarfieldBase();
                const auto prefix = [](std::uintptr_t fn, std::initializer_list<std::uint8_t> bytes) {
                    if (!Util::IsReadableRange(fn, bytes.size())) return false;
                    return std::equal(bytes.begin(), bytes.end(), reinterpret_cast<const std::uint8_t*>(fn));
                };
                n.ready = base != 0 &&
                    n.modelStorage > base && n.geometryStorage > base && n.effectStorage > base &&
                    n.modelVtable > base && n.geometryVtable > base && n.effectVtable > base &&
                    n.bsGeometryVtable > base &&
                    n.allocateModel > base && n.releaseModel > base && n.releaseEffect > base &&
                    n.setForeignKeys > base && n.setFadeRGBA > base && n.syncFadeModel > base &&
                    n.setModelBounds > base && n.setModelFlags > base && n.setModelSceneBinding > base &&
                    n.unbindGeometry > base && n.bindGeometry > base &&
                    n.returnThis > base &&
                    prefix(n.allocateModel, { 0x48,0x89,0x5C,0x24,0x18,0x48,0x89,0x6C,0x24,0x20,0x56,0x57,0x41,0x54,0x41,0x56 }) &&
                    prefix(n.releaseModel, { 0x48,0x83,0xEC,0x28,0x4C,0x8B,0xC1,0x4C,0x8B,0x0D }) &&
                    prefix(n.releaseEffect, { 0x48,0x83,0xEC,0x28,0x4C,0x8B,0xC1,0x4C,0x8B,0x0D,0xF2,0xBA,0x1A,0x05,0x4D,0x85 }) &&
                    prefix(n.setForeignKeys, { 0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x6C,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x48 }) &&
                    prefix(n.setFadeRGBA, { 0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x74,0x24,0x10,0x57,0x48,0x83,0xEC,0x30,0x8B }) &&
                    prefix(n.syncFadeModel, { 0x40,0x53,0x55,0x56,0x57,0x41,0x54,0x41,0x56,0x41,0x57,0x48,0x83,0xEC,0x30,0x48 }) &&
                    prefix(n.setModelBounds, { 0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x6C,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x57 }) &&
                    prefix(n.setModelFlags, { 0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x6C,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x57 }) &&
                    prefix(n.setModelSceneBinding, { 0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x6C,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x57 }) &&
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

        bool ReadModelU16(std::uint32_t model, std::uintptr_t column, std::uint16_t& value)
        {
            const auto& n = Resolve();
            std::uintptr_t storage{}, data{};
            std::uint32_t row{};
            return Storage(n.modelStorage, n.modelVtable, storage) &&
                Row(storage, column, model, kModelCapacity, data, row) &&
                Read::U16(data + static_cast<std::uintptr_t>(row) * 2, value);
        }

        bool ReadModelU32(std::uint32_t model, std::uintptr_t column, std::uint32_t& value)
        {
            const auto& n = Resolve();
            std::uintptr_t storage{}, data{};
            std::uint32_t row{};
            return Storage(n.modelStorage, n.modelVtable, storage) &&
                Row(storage, column, model, kModelCapacity, data, row) &&
                Read::U32(data + static_cast<std::uintptr_t>(row) * 4, value);
        }

        bool ReadModelFloat(std::uint32_t model, std::uintptr_t column, float& value)
        {
            std::uint32_t bits{};
            if (!ReadModelU32(model, column, bits)) return false;
            value = std::bit_cast<float>(bits);
            return true;
        }

        bool ReadModelBounds(std::uint32_t model, std::array<float, 6>& bounds)
        {
            const auto& n = Resolve();
            std::uintptr_t storage{}, data{};
            std::uint32_t row{};
            if (!Storage(n.modelStorage, n.modelVtable, storage) ||
                !Row(storage, kModelBoundsColumn, model, kModelCapacity, data, row)) return false;
            const auto address = data + static_cast<std::uintptr_t>(row) * 0x18;
            for (std::size_t i = 0; i < bounds.size(); ++i) {
                std::uint32_t bits{};
                if (!Read::U32(address + i * 4, bits)) return false;
                bounds[i] = std::bit_cast<float>(bits);
            }
            return true;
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
                    if (Read::Pointer(address, vtable) && Read::Pointer(vtable + 0x38, slot) &&
                        slot == Resolve().returnThis && Read::U32(address + kFadeNodeModelHandle, handle) &&
                        (handle & kInvalid) != kInvalid) {
                        return handle;
                    }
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

        void SetFadeRGBA(FadeNodeProxy& proxy, std::uint32_t rgba)
        {
            reinterpret_cast<void (*)(FadeNodeProxy*, std::uint32_t)>(Resolve().setFadeRGBA)(&proxy, rgba);
        }

        void SyncFadeModel(FadeNodeProxy& proxy)
        {
            reinterpret_cast<void (*)(FadeNodeProxy*)>(Resolve().syncFadeModel)(&proxy);
        }

        void SetModelFlags(std::uint32_t model, std::uint16_t flags)
        {
            reinterpret_cast<void (*)(std::uint32_t*, std::uint16_t*)>(Resolve().setModelFlags)(&model, &flags);
        }

        void SetModelBounds(std::uint32_t model, const std::array<float, 6>& bounds)
        {
            reinterpret_cast<void (*)(std::uint32_t*, const float*)>(Resolve().setModelBounds)(&model, bounds.data());
        }

        void SetModelSceneBinding(std::uint32_t model, std::uint32_t binding)
        {
            reinterpret_cast<void (*)(std::uint32_t*, std::uint32_t*)>(Resolve().setModelSceneBinding)(&model, &binding);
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
        m_effect = kInvalid;
        m_alpha = 1.0F;
        m_rgba = kOpaqueWhite;
        m_flags.reset();
        m_bounds.reset();
        m_sceneBinding.reset();
        m_invRadius.reset();
        m_modelDirty = false;
        m_reportedBind = false;
        m_reportedMirror = false;
        REX::INFO("[GeometryFade] allocated private renderer Model {:08X}", m_model);
        return true;
    }

    // The renderer's per-frame Model LOD array is allocated from uninitialized
    // frame scratch memory and populated only for scene-registered Models.
    // Mirroring the owner's flags, bounds, LOD scale, and scene binding keeps
    // multi-LOD geometry (such as helmets) from reading garbage LOD/crossfade
    // values or losing first-person Model flags (0x1008).
    void GeometryModelFade::MirrorOwner(std::uint32_t owner)
    {
        if (m_model == kInvalid || (owner & kInvalid) == kInvalid || owner == m_model) return;
        std::uint16_t flags{};
        if (ReadModelU16(owner, kModelFlagsColumn, flags) && (!m_flags || *m_flags != flags)) {
            SetModelFlags(m_model, flags);
            m_flags = flags;
        }
        std::array<float, 6> bounds{};
        if (ReadModelBounds(owner, bounds) && (!m_bounds || *m_bounds != bounds)) {
            SetModelBounds(m_model, bounds);
            m_bounds = bounds;
        }
        float invRadius{};
        if (ReadModelFloat(owner, kModelInvRadiusColumn, invRadius) && std::isfinite(invRadius) &&
            (!m_invRadius || std::abs(invRadius - *m_invRadius) > 1e-7F)) {
            m_invRadius = invRadius;
            m_modelDirty = true;
        }
        std::uint32_t binding{};
        if (ReadModelU32(owner, kModelSceneBindingColumn, binding) && binding != kUnboundScene &&
            (!m_sceneBinding || *m_sceneBinding != binding)) {
            SetModelSceneBinding(m_model, binding);
            m_sceneBinding = binding;
        }
        if (!m_reportedMirror && m_sceneBinding) {
            REX::INFO("[GeometryFade] mirrored Model {:08X} -> {:08X} (flags={:04X} scene={:08X} invRadius={:.4f})",
                owner, m_model, m_flags.value_or(0), *m_sceneBinding, m_invRadius.value_or(1.0F));
            m_reportedMirror = true;
        }
    }

    void GeometryModelFade::SyncModelState()
    {
        if (m_model == kInvalid) return;
        const auto& n = Resolve();
        std::uintptr_t storage{};
        if (!Storage(n.modelStorage, n.modelVtable, storage)) return;
        FadeNodeProxy proxy;
        proxy.WriteU32(0x118, 0U);
        proxy.WriteU32(0x188, m_model);
        proxy.WriteU32(0x18C, m_effect);
        proxy.WriteF32(0x198, m_invRadius.value_or(1.0F));
        proxy.WriteF32(0x1AC, 1.0F);
        proxy.WriteF32(0x1B4, m_channel == Channel::ForceFade ? m_alpha : 1.0F);
        proxy.WriteU8(0x1BF, 1U);
        SyncFadeModel(proxy);
        m_modelDirty = false;
    }

    bool GeometryModelFade::Apply(const RE::NiPointer<RE::NiAVObject>& object, float opacity)
    {
        if (!object || !std::isfinite(opacity) || !Supported()) return false;
        std::uint32_t geometry{};
        std::uint64_t keys{};
        if (!GeometryHandle(object.get(), geometry) || !ReadForeignKeys(geometry, keys) || !EnsureModel()) return false;
        auto found = std::ranges::find(m_entries, object, &Entry::object);
        if (found == m_entries.end()) found = m_entries.insert(found, Entry{ .object = object, .originalKeys = keys });
        found->geometry = geometry;
        const auto owner = OwnerModel(object.get());
        MirrorOwner((owner & kInvalid) != kInvalid ? owner : static_cast<std::uint32_t>(found->originalKeys));
        // A newly drawn prop can receive its first scene binding after this tick.
        // Set the Model opacity before any geometry begins rendering with it.
        const float alpha = std::clamp(opacity, 0.0F, 1.0F);
        if (m_channel == Channel::MaterialAlpha) {
            const auto alphaByte = static_cast<std::uint32_t>(std::clamp<long>(std::lround(alpha * 255.0F), 0L, 255L));
            const std::uint32_t rgba = 0x00FFFFFFU | (alphaByte << 24);
            if (rgba != m_rgba) {
                const auto& n = Resolve();
                std::uintptr_t effectStorage{};
                if (Storage(n.effectStorage, n.effectVtable, effectStorage)) {
                    FadeNodeProxy proxy;
                    proxy.WriteU32(0x18C, m_effect);
                    SetFadeRGBA(proxy, rgba);
                    const auto updated = proxy.ReadU32(0x18C);
                    if (updated != m_effect) {
                        m_effect = updated;
                        m_modelDirty = true;
                        REX::INFO("[GeometryFade] allocated private fade effect {:08X} for Model {:08X}", m_effect, m_model);
                    }
                    m_rgba = rgba;
                }
            }
        } else if (alpha != m_alpha) {
            m_alpha = alpha;
            m_modelDirty = true;
        }
        if (m_modelDirty) SyncModelState();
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
        const auto& n = Resolve();
        if (m_model != kInvalid) {
            // Renderer storage outlives worlds: clear our Model columns under lock, then free it.
            std::uintptr_t storage{};
            if (Storage(n.modelStorage, n.modelVtable, storage)) {
                FadeNodeProxy proxy;
                proxy.WriteU32(0x118, 0U);
                proxy.WriteU32(0x188, m_model);
                proxy.WriteU32(0x18C, kInvalid);
                proxy.WriteF32(0x198, 1.0F);
                proxy.WriteF32(0x1AC, 1.0F);
                proxy.WriteF32(0x1B4, 1.0F);
                proxy.WriteU8(0x1BF, 1U);
                SyncFadeModel(proxy);
                std::uint32_t handle = m_model;
                reinterpret_cast<void (*)(std::uint32_t*)>(n.releaseModel)(&handle);
            }
            REX::INFO("[GeometryFade] released private renderer Model {:08X}", m_model);
            m_model = kInvalid;
        }
        if (m_effect != kInvalid) {
            std::uintptr_t storage{};
            if (Storage(n.effectStorage, n.effectVtable, storage)) {
                std::uint32_t handle = m_effect;
                reinterpret_cast<void (*)(std::uint32_t*)>(n.releaseEffect)(&handle);
            }
            REX::INFO("[GeometryFade] released private fade effect {:08X}", m_effect);
            m_effect = kInvalid;
        }
        m_alpha = 1.0F;
        m_rgba = kOpaqueWhite;
        m_flags.reset();
        m_bounds.reset();
        m_sceneBinding.reset();
        m_invRadius.reset();
        m_modelDirty = false;
        m_reportedBind = false;
        m_reportedMirror = false;
    }

}
