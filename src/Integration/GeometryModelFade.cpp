#include "Integration/GeometryModelFade.h"

#include "RE/B/BSFadeNode.h"

#include <cmath>
#include <cstring>

namespace SuitProtocol
{
    namespace
    {
        constexpr std::uint32_t kInvalid = GeometryModelFade::kInvalidHandle;
        // 1.16.244 layouts; see OSF RE module rendering.hair_model_fade.
        constexpr std::uintptr_t kNiAVObjectFlags = offsetof(RE::NiAVObject, flags);
        constexpr std::uint64_t kFadeNodeFlag = 1ULL << 14;
        constexpr std::uintptr_t kFadeNodeModelHandle = offsetof(RE::BSFadeNode, modelHandle);
        // BSFadeNode fade fields the two native fade writers read. Renderer
        // internals; not modelled in CommonLibSF.
        constexpr std::size_t kFadeNodeEffectHandle = 0x18C;
        constexpr std::size_t kFadeNodeInvRadius = 0x198;
        constexpr std::size_t kFadeNodeInstanceAlpha = 0x1AC;
        constexpr std::size_t kFadeNodeForceFade = 0x1B4;
        constexpr std::size_t kFadeNodeForceFadeEnabled = 0x1BF;
        constexpr std::uintptr_t kGeometryRendererHandle = 0x1F0;       // BSGeometry: Geometry handle
        constexpr std::uintptr_t kGeometryForeignKeysColumn = 0xE8;     // Geometry: u64 {Model, other}
        constexpr std::uintptr_t kGeometrySceneBindingColumn = 0x108;   // Geometry: u32 scene binding
        constexpr std::uintptr_t kModelFlagsColumn = 0xF0;              // Model: u16 flags (e.g. 1P 0x1008)
        constexpr std::uintptr_t kModelBoundsColumn = 0x110;            // Model: float[6] center + extent
        constexpr std::uintptr_t kModelSceneBindingColumn = 0x118;      // Model: u32 scene binding
        constexpr std::uintptr_t kModelInvRadiusColumn = 0x120;         // Model: float 1/radius LOD scale
        constexpr std::uintptr_t kColumnRowIndex = 0x2C8;               // u32 row per handle index, 0 = default
        constexpr std::uintptr_t kColumnRowData = 0x3C8;
        constexpr std::uint32_t kUnboundScene = 0xFFFF0000;             // {0, 0, 0xFFFF}
        constexpr std::uint32_t kOpaqueWhite = 0xFFFFFFFFU;

        // Stand-in BSFadeNode for SetFadeRGBA (ID 126966, reads only the effect
        // handle) and SyncFadeModel (ID 126961, reads only flags, the model and
        // effect handles and the fade fields above). Zero-initialized so no
        // other field carries garbage.
        struct alignas(16) FadeNodeProxy
        {
            std::byte bytes[sizeof(RE::BSFadeNode)]{};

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
            std::uintptr_t modelStorage{}, geometryStorage{};
            std::uintptr_t allocateModel{}, releaseModel{}, releaseEffect{};
            std::uintptr_t setForeignKeys{}, setFadeRGBA{}, syncFadeModel{};
            std::uintptr_t setModelBounds{}, setModelFlags{}, setModelSceneBinding{};
            std::uintptr_t unbindGeometry{}, bindGeometry{};
        };

        const Native& Resolve()
        {
            static const Native native = [] {
                Native n;
                const auto resolve = [](std::uint64_t id) { return REL::Relocation<std::uintptr_t>{ REL::ID(id) }.address(); };
                n.modelStorage = resolve(837386);       // StorageTable::Model storage pointer
                n.geometryStorage = resolve(837371);    // StorageTable::Geometry storage pointer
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
                return n;
            }();
            return native;
        }

        template <class T>
        T Load(std::uintptr_t address)
        {
            T value;
            std::memcpy(&value, reinterpret_cast<const void*>(address), sizeof(T));
            return value;
        }

        // A handle's value in one storage column, or nothing while the column
        // has no rows. The renderer owns the storage for the whole session.
        template <class T>
        std::optional<T> Cell(std::uintptr_t storageGlobal, std::uintptr_t columnOffset, std::uint32_t handle)
        {
            const auto storage = Load<std::uintptr_t>(storageGlobal);
            if (!storage) return std::nullopt;
            const auto column = Load<std::uintptr_t>(storage + columnOffset);
            if (!column) return std::nullopt;
            const auto rows = Load<std::uintptr_t>(column + kColumnRowIndex);
            const auto data = Load<std::uintptr_t>(column + kColumnRowData);
            if (!rows || !data) return std::nullopt;
            const auto row = Load<std::uint32_t>(rows + static_cast<std::uintptr_t>(handle & kInvalid) * sizeof(std::uint32_t));
            return Load<T>(data + static_cast<std::uintptr_t>(row) * sizeof(T));
        }

        std::optional<std::uint64_t> ForeignKeys(std::uint32_t geometry)
        {
            return Cell<std::uint64_t>(Resolve().geometryStorage, kGeometryForeignKeysColumn, geometry);
        }

        bool GeometryHandle(RE::NiAVObject* object, std::uint32_t& handle)
        {
            const auto* geometry = object ? object->GetAsBSGeometry() : nullptr;
            if (!geometry) return false;
            handle = Load<std::uint32_t>(reinterpret_cast<std::uintptr_t>(geometry) + kGeometryRendererHandle);
            return (handle & kInvalid) != kInvalid;
        }

        // The Model the engine keys this geometry to: the nearest ancestor
        // flagged as a fade node, resolved through GetAsFadeNode as the engine does.
        std::uint32_t OwnerModel(RE::NiAVObject* object)
        {
            for (auto* node = object; node; node = node->parent) {
                if (!(node->flags & kFadeNodeFlag)) continue;
                const auto* fade = node->GetAsFadeNode();
                if (fade && (fade->modelHandle & kInvalid) != kInvalid) return fade->modelHandle;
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
            const auto& n = Resolve();
            auto binding = Cell<std::uint32_t>(n.geometryStorage, kGeometrySceneBindingColumn, geometry);
            if (!binding || *binding == kUnboundScene) return false;
            // Both natives take the handle by pointer; pass each a fresh copy.
            auto handle = geometry;
            reinterpret_cast<void (*)(std::uint32_t*)>(n.unbindGeometry)(&handle);
            handle = geometry;
            reinterpret_cast<void (*)(std::uint32_t*, std::uint32_t*)>(n.bindGeometry)(&*binding, &handle);
            return true;
        }
    }

    bool GeometryModelFade::EnsureModel()
    {
        if (m_model != kInvalid) return true;
        std::uint32_t handle = kInvalid;
        if (!reinterpret_cast<bool (*)(std::uint32_t*)>(Resolve().allocateModel)(&handle) || (handle & kInvalid) == kInvalid) {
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
        REX::DEBUG("[GeometryFade] allocated private renderer Model {:08X}", m_model);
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
        const auto storage = Resolve().modelStorage;
        if (const auto flags = Cell<std::uint16_t>(storage, kModelFlagsColumn, owner); flags && m_flags != flags) {
            SetModelFlags(m_model, *flags);
            m_flags = flags;
        }
        if (const auto bounds = Cell<std::array<float, 6>>(storage, kModelBoundsColumn, owner); bounds && m_bounds != bounds) {
            SetModelBounds(m_model, *bounds);
            m_bounds = bounds;
        }
        if (const auto invRadius = Cell<float>(storage, kModelInvRadiusColumn, owner); invRadius && std::isfinite(*invRadius) &&
            (!m_invRadius || std::abs(*invRadius - *m_invRadius) > 1e-7F)) {
            m_invRadius = invRadius;
            m_modelDirty = true;
        }
        if (const auto binding = Cell<std::uint32_t>(storage, kModelSceneBindingColumn, owner);
            binding && *binding != kUnboundScene && m_sceneBinding != binding) {
            SetModelSceneBinding(m_model, *binding);
            m_sceneBinding = binding;
        }
        if (!m_reportedMirror && m_sceneBinding) {
            REX::DEBUG("[GeometryFade] mirrored Model {:08X} -> {:08X} (flags={:04X} scene={:08X} invRadius={:.4f})",
                owner, m_model, m_flags.value_or(0), *m_sceneBinding, m_invRadius.value_or(1.0F));
            m_reportedMirror = true;
        }
    }

    void GeometryModelFade::SyncModelState()
    {
        if (m_model == kInvalid) return;
        FadeNodeProxy proxy;
        proxy.WriteU32(kNiAVObjectFlags, 0U);
        proxy.WriteU32(kFadeNodeModelHandle, m_model);
        proxy.WriteU32(kFadeNodeEffectHandle, m_effect);
        proxy.WriteF32(kFadeNodeInvRadius, m_invRadius.value_or(1.0F));
        proxy.WriteF32(kFadeNodeInstanceAlpha, 1.0F);
        proxy.WriteF32(kFadeNodeForceFade, m_channel == Channel::ForceFade ? m_alpha : 1.0F);
        proxy.WriteU8(kFadeNodeForceFadeEnabled, 1U);
        SyncFadeModel(proxy);
        m_modelDirty = false;
    }

    bool GeometryModelFade::Apply(const RE::NiPointer<RE::NiAVObject>& object, float opacity)
    {
        return Apply(std::span{ &object, 1 }, opacity) > 0;
    }

    std::size_t GeometryModelFade::Apply(std::span<const RE::NiPointer<RE::NiAVObject>> objects, float opacity)
    {
        if (objects.empty() || !std::isfinite(opacity)) return 0;
        const float alpha = std::clamp(opacity, 0.0F, 1.0F);
        bool opacityUpdated = false;
        std::uint32_t mirroredOwner = kInvalid;
        std::size_t applied = 0;
        for (const auto& object : objects) {
            if (!object) continue;
            std::uint32_t geometry{};
            if (!GeometryHandle(object.get(), geometry)) continue;
            const auto keys = ForeignKeys(geometry);
            if (!keys || !EnsureModel()) continue;
            auto found = std::ranges::find(m_entries, object, &Entry::object);
            if (found == m_entries.end()) found = m_entries.insert(found, Entry{ .object = object, .binding = { .originalKeys = *keys } });
            const auto owner = OwnerModel(object.get());
            const auto currentModel = static_cast<std::uint32_t>(*keys);
            const auto targetOwner = owner != kInvalid ? owner :
                (currentModel == m_model ? static_cast<std::uint32_t>(found->binding.originalKeys) : currentModel);
            if (targetOwner != mirroredOwner) {
                MirrorOwner(targetOwner);
                mirroredOwner = targetOwner;
            }
            if (!opacityUpdated) {
                // A newly drawn prop can receive its first scene binding after this tick.
                // Set the Model opacity before any geometry begins rendering with it.
                if (m_channel == Channel::MaterialAlpha) {
                    const auto alphaByte = static_cast<std::uint32_t>(std::clamp<long>(std::lround(alpha * 255.0F), 0L, 255L));
                    const std::uint32_t rgba = 0x00FFFFFFU | (alphaByte << 24);
                    if (rgba != m_rgba) {
                        FadeNodeProxy proxy;
                        proxy.WriteU32(kFadeNodeEffectHandle, m_effect);
                        SetFadeRGBA(proxy, rgba);
                        const auto updated = proxy.ReadU32(kFadeNodeEffectHandle);
                        if (updated != m_effect) {
                            m_effect = updated;
                            m_modelDirty = true;
                            REX::DEBUG("[GeometryFade] allocated private fade effect {:08X} for Model {:08X}", m_effect, m_model);
                        }
                        m_rgba = rgba;
                    }
                } else if (alpha != m_alpha) {
                    m_alpha = alpha;
                    m_modelDirty = true;
                }
                opacityUpdated = true;
            }
            if (m_modelDirty) SyncModelState();
            const auto setKeys = [&](std::uint64_t updated) {
                SetForeignKeys(geometry, updated);
                const auto after = ForeignKeys(geometry);
                return after && static_cast<std::uint32_t>(*after) == m_model;
            };
            if (found->binding.Apply(geometry, *keys, m_model, setKeys, [&] { return Reregister(geometry); })) {
                if (!m_reportedBind) {
                    if (m_channel == Channel::MaterialAlpha) {
                        REX::INFO("[GeometryFade] '{}' geometry {:08X} bound and re-registered to Model {:08X}",
                            object->name.c_str(), geometry, m_model);
                    } else {
                        REX::DEBUG("[GeometryFade] '{}' geometry {:08X} bound and re-registered to Model {:08X}",
                            object->name.c_str(), geometry, m_model);
                    }
                    m_reportedBind = true;
                }
                ++applied;
            }
        }
        return applied;
    }

    void GeometryModelFade::Restore()
    {
        for (const auto& entry : m_entries) {
            std::uint32_t geometry{};
            if (m_model == kInvalid || !GeometryHandle(entry.object.get(), geometry) || geometry != entry.binding.geometry) continue;
            const auto keys = ForeignKeys(geometry);
            if (!keys || static_cast<std::uint32_t>(*keys) != m_model) continue; // The engine already owns these keys.
            const auto owner = OwnerModel(entry.object.get());
            const auto target = owner != kInvalid ? owner : static_cast<std::uint32_t>(entry.binding.originalKeys);
            SetForeignKeys(geometry, (*keys & 0xFFFFFFFF00000000ULL) | target);
            const bool registered = Reregister(geometry);
            REX::DEBUG("[GeometryFade] '{}' geometry {:08X} restored to Model {:08X}{}{}",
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
            FadeNodeProxy proxy;
            proxy.WriteU32(kNiAVObjectFlags, 0U);
            proxy.WriteU32(kFadeNodeModelHandle, m_model);
            proxy.WriteU32(kFadeNodeEffectHandle, kInvalid);
            proxy.WriteF32(kFadeNodeInvRadius, 1.0F);
            proxy.WriteF32(kFadeNodeInstanceAlpha, 1.0F);
            proxy.WriteF32(kFadeNodeForceFade, 1.0F);
            proxy.WriteU8(kFadeNodeForceFadeEnabled, 1U);
            SyncFadeModel(proxy);
            std::uint32_t handle = m_model;
            reinterpret_cast<void (*)(std::uint32_t*)>(n.releaseModel)(&handle);
            if (m_channel == Channel::MaterialAlpha) {
                REX::INFO("[GeometryFade] released private renderer Model {:08X}", m_model);
            } else {
                REX::DEBUG("[GeometryFade] released private renderer Model {:08X}", m_model);
            }
            m_model = kInvalid;
        }
        if (m_effect != kInvalid) {
            std::uint32_t handle = m_effect;
            reinterpret_cast<void (*)(std::uint32_t*)>(n.releaseEffect)(&handle);
            REX::DEBUG("[GeometryFade] released private fade effect {:08X}", m_effect);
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
