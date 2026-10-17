#include "Integration/HairModelFade.h"

#include "Util/SceneGraphRead.h"
#include "Util/StarfieldRuntime.h"

namespace SuitProtocol
{
	namespace
	{
		namespace Read = OSF::RE::GraphRead;

		constexpr std::uint32_t kInvalid = HairModelFade::kInvalidHandle;
		// 1.16.244 layouts; see OSF RE module rendering.hair_model_fade.
		constexpr std::uintptr_t kNiAVObjectParent = 0x38;
		constexpr std::uintptr_t kNiAVObjectFlags = 0x118;
		constexpr std::uint64_t  kFadeNodeFlag = 1ULL << 14;
		constexpr std::uintptr_t kFadeNodeModelHandle = 0x188;          // BSFadeNode: Model handle
		constexpr std::uintptr_t kGeometryRendererHandle = 0x1F0;       // BSGeometry: Geometry handle
		constexpr std::uintptr_t kGeometryForeignKeysColumn = 0xE8;     // Geometry: u64 {Model, other}
		constexpr std::uintptr_t kGeometrySceneBindingColumn = 0x108;   // Geometry: u32 scene binding
		constexpr std::uintptr_t kModelForceFadeColumn = 0x100;         // Model: float, default 1
		constexpr std::uintptr_t kColumnRowIndex = 0x2C8;               // u32 row per handle index, 0 = default
		constexpr std::uintptr_t kColumnRowData = 0x3C8;
		constexpr std::uint32_t  kModelCapacity = 0x40000;
		constexpr std::uint32_t  kGeometryCapacity = 0xCBF00;
		constexpr std::uint32_t  kUnboundScene = 0xFFFF0000;             // {0, 0, 0xFFFF}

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
				const auto prefix = [](std::uintptr_t a_fn, std::initializer_list<std::uint8_t> a_bytes) {
					if (!Util::IsReadableRange(a_fn, a_bytes.size())) return false;
					return std::equal(a_bytes.begin(), a_bytes.end(), reinterpret_cast<const std::uint8_t*>(a_fn));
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
				REX::INFO("[HairFade] renderer model fade contract {}", n.ready ? "verified" : "REJECTED");
				return n;
			}();
			return native;
		}

		// Storage objects belong to the renderer; validate their type on use.
		bool Storage(std::uintptr_t a_global, std::uintptr_t a_vtable, std::uintptr_t& a_storage)
		{
			std::uintptr_t vtable{};
			return Read::Pointer(a_global, a_storage) && a_storage &&
				Read::Pointer(a_storage, vtable) && vtable == a_vtable;
		}

		bool Row(std::uintptr_t a_storage, std::uintptr_t a_column, std::uint32_t a_handle,
			std::uint32_t a_capacity, std::uintptr_t& a_data, std::uint32_t& a_row)
		{
			const auto index = a_handle & kInvalid;
			std::uintptr_t column{}, rows{};
			return index < a_capacity &&
				Read::Pointer(a_storage + a_column, column) && column &&
				Read::Pointer(column + kColumnRowIndex, rows) && rows &&
				Read::Pointer(column + kColumnRowData, a_data) && a_data &&
				Read::U32(rows + static_cast<std::uintptr_t>(index) * 4, a_row);
		}

		bool ReadGeometryU32(std::uint32_t a_geometry, std::uintptr_t a_column, std::uint32_t a_stride,
			std::uint32_t a_offset, std::uint32_t& a_value)
		{
			const auto& n = Resolve();
			std::uintptr_t storage{}, data{};
			std::uint32_t row{};
			return Storage(n.geometryStorage, n.geometryVtable, storage) &&
				Row(storage, a_column, a_geometry, kGeometryCapacity, data, row) &&
				Read::U32(data + static_cast<std::uintptr_t>(row) * a_stride + a_offset, a_value);
		}

		bool ReadForeignKeys(std::uint32_t a_geometry, std::uint64_t& a_keys)
		{
			std::uint32_t low{}, high{};
			if (!ReadGeometryU32(a_geometry, kGeometryForeignKeysColumn, 8, 0, low) ||
				!ReadGeometryU32(a_geometry, kGeometryForeignKeysColumn, 8, 4, high)) return false;
			a_keys = (static_cast<std::uint64_t>(high) << 32) | low;
			return true;
		}

		bool ReadForceFade(std::uint32_t a_model, float& a_alpha, bool& a_present)
		{
			const auto& n = Resolve();
			std::uintptr_t storage{}, data{};
			std::uint32_t row{}, bits{};
			if (!Storage(n.modelStorage, n.modelVtable, storage) ||
				!Row(storage, kModelForceFadeColumn, a_model, kModelCapacity, data, row) ||
				!Read::U32(data + static_cast<std::uintptr_t>(row) * 4, bits)) return false;
			a_present = row != 0;
			std::memcpy(&a_alpha, &bits, sizeof(a_alpha));
			return true;
		}

		bool GeometryHandle(RE::NiAVObject* a_object, std::uint32_t& a_handle)
		{
			const auto address = reinterpret_cast<std::uintptr_t>(a_object);
			std::uintptr_t vtable{};
			return a_object && Read::Pointer(address, vtable) && vtable == Resolve().bsGeometryVtable &&
				Read::U32(address + kGeometryRendererHandle, a_handle) && (a_handle & kInvalid) != kInvalid;
		}

		// The Model the engine keys this geometry to: the nearest ancestor
		// flagged as a fade node, resolved through GetAsFadeNode as the engine does.
		std::uint32_t OwnerModel(RE::NiAVObject* a_object)
		{
			auto address = reinterpret_cast<std::uintptr_t>(a_object);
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

		void SetForeignKeys(std::uint32_t a_geometry, std::uint64_t a_keys)
		{
			reinterpret_cast<void (*)(std::uint32_t, std::uint64_t*)>(Resolve().setForeignKeys)(a_geometry, &a_keys);
		}

		void SetForceFade(std::uint32_t a_model, float a_alpha)
		{
			reinterpret_cast<void (*)(std::uint32_t*, float*)>(Resolve().setForceFade)(&a_model, &a_alpha);
		}

		// The renderer reads ForeignKeys into its registration only when the
		// scene binding changes: remove and restore the same binding.
		bool Reregister(std::uint32_t a_geometry)
		{
			std::uint32_t binding{};
			if (!ReadGeometryU32(a_geometry, kGeometrySceneBindingColumn, 4, 0, binding) || binding == kUnboundScene) return false;
			const auto& n = Resolve();
			std::uint32_t geometry = a_geometry;
			reinterpret_cast<void (*)(std::uint32_t*)>(n.unbindGeometry)(&geometry);
			geometry = a_geometry;
			reinterpret_cast<void (*)(std::uint32_t*, std::uint32_t*)>(n.bindGeometry)(&binding, &geometry);
			return true;
		}
	}

	bool HairModelFade::Supported()
	{
		return Resolve().ready;
	}

	bool HairModelFade::EnsureModel()
	{
		if (_model != kInvalid) return true;
		const auto& n = Resolve();
		std::uintptr_t storage{};
		if (!n.ready || !Storage(n.modelStorage, n.modelVtable, storage)) return false;
		std::uint32_t handle = kInvalid;
		if (!reinterpret_cast<bool (*)(std::uint32_t*)>(n.allocateModel)(&handle) || (handle & kInvalid) == kInvalid) {
			REX::WARN("[HairFade] renderer Model allocation failed");
			return false;
		}
		_model = handle;
		_alpha = 1.0F;
		_reportedBind = false;
		REX::INFO("[HairFade] allocated private renderer Model {:08X}", _model);
		return true;
	}

	bool HairModelFade::Apply(const RE::NiPointer<RE::NiAVObject>& a_geometry, float a_alpha)
	{
		if (!a_geometry || !std::isfinite(a_alpha) || !EnsureModel()) return false;
		std::uint32_t geometry{};
		std::uint64_t keys{};
		if (!GeometryHandle(a_geometry.get(), geometry) || !ReadForeignKeys(geometry, keys)) return false;
		auto found = std::ranges::find_if(_entries, [&](const Entry& e) { return e.object == a_geometry; });
		if (found == _entries.end()) {
			_entries.push_back(Entry{ .object = a_geometry, .geometry = geometry, .originalKeys = keys });
			found = std::prev(_entries.end());
		}
		found->geometry = geometry;
		if (static_cast<std::uint32_t>(keys) != _model) {
			// Not ours (first bind, or the engine re-keyed it): remember its Model.
			found->originalKeys = keys;
			SetForeignKeys(geometry, (keys & 0xFFFFFFFF00000000ULL) | _model);
			std::uint64_t after{};
			const bool bound = ReadForeignKeys(geometry, after) && static_cast<std::uint32_t>(after) == _model;
			const bool registered = bound && Reregister(geometry);
			if (!_reportedBind || !registered) {
				REX::INFO("[HairFade] '{}' geometry {:08X} keys {:016X} -> {:016X} ({})",
					a_geometry->name.c_str(), geometry, keys, after,
					registered ? "bound and re-registered" : bound ? "bound, NOT re-registered" : "REJECTED");
				_reportedBind = true;
			}
			if (!registered) return false;
		}
		const float alpha = std::clamp(a_alpha, 0.0F, 1.0F);
		if (alpha != _alpha) {
			SetForceFade(_model, alpha);
			_alpha = alpha;
		}
		return true;
	}

	void HairModelFade::Restore()
	{
		for (const auto& entry : _entries) {
			std::uint32_t geometry{};
			std::uint64_t keys{};
			if (_model == kInvalid || !GeometryHandle(entry.object.get(), geometry) ||
				geometry != entry.geometry || !ReadForeignKeys(geometry, keys) ||
				static_cast<std::uint32_t>(keys) != _model) continue;  // The engine already owns these keys.
			const auto owner = OwnerModel(entry.object.get());
			const auto target = owner != kInvalid ? owner : static_cast<std::uint32_t>(entry.originalKeys);
			SetForeignKeys(geometry, (keys & 0xFFFFFFFF00000000ULL) | target);
			const bool registered = Reregister(geometry);
			REX::INFO("[HairFade] '{}' geometry {:08X} restored to Model {:08X}{}{}",
				entry.object->name.c_str(), geometry, target, owner == kInvalid ? " (saved original)" : "",
				registered ? "" : " (scene binding unchanged)");
		}
		Discard();
	}

	void HairModelFade::Discard()
	{
		_entries.clear();
		if (_model == kInvalid) return;
		// Renderer storage outlives worlds: clear our row, then free it.
		SetForceFade(_model, 1.0F);
		std::uint32_t handle = _model;
		reinterpret_cast<void (*)(std::uint32_t*)>(Resolve().releaseModel)(&handle);
		REX::INFO("[HairFade] released private renderer Model {:08X}", _model);
		_model = kInvalid;
		_alpha = 1.0F;
	}

	void HairModelFade::LogState() const
	{
		float alpha{};
		bool present{};
		const bool read = _model != kInvalid && ReadForceFade(_model, alpha, present);
		REX::INFO("[HairFade] state: private Model {:08X}, fade {} ({}), {} entries",
			_model, read ? alpha : -1.0F, present ? "row present" : "default row", _entries.size());
		for (const auto& entry : _entries) {
			std::uint32_t geometry{};
			std::uint64_t keys{};
			const bool ok = GeometryHandle(entry.object.get(), geometry) && ReadForeignKeys(geometry, keys);
			REX::INFO("[HairFade]   '{}' geometry {:08X} keys {:016X} original {:016X} owner {:08X}{}",
				entry.object->name.c_str(), geometry, keys, entry.originalKeys, OwnerModel(entry.object.get()),
				ok ? "" : " (unreadable)");
		}
	}
}
