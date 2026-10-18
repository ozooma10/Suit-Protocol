#include "Integration/HairHatProbe.h"

#ifdef SUIT_PROTOCOL_HAIR_COMPRESS_PROBE

#include "Util/SceneGraph.h"
#include "Util/SceneGraphRead.h"
#include "Util/StarfieldRuntime.h"

namespace SuitProtocol
{
	namespace
	{
		namespace Read = OSF::RE::GraphRead;

		// 1.16.244: BSFaceGenAnimationData vtable (VTABLE ID 427138) and the static
		// 104-entry perf morph name table (16-byte BSFixedString entries, built by
		// 0x14021A540; 0x142BE2180 maps each morph file onto it).
		constexpr std::uintptr_t kFadVtableRva = 0x4C0A200;
		constexpr std::uintptr_t kChannelNamesRva = 0x5F8D5E0;
		constexpr std::uintptr_t kChannelStride = 0x10;
		// Constructor 0x140D83EE0 zeroes two 0x1A0-byte (104-float) arrays.
		constexpr std::uintptr_t kWeightsA = 0x18;
		constexpr std::uintptr_t kWeightsB = 0x1B8;
		// NiObjectNET+0x30 extra-data container: count at +0, pointer array at +8
		// (engine.native_bone_springs). Read only, bounded.
		constexpr std::uintptr_t kExtraContainer = 0x30;
		constexpr std::uint32_t  kMaxExtra = 64;
		constexpr std::uintptr_t kFadOwnerSlot = 0x180;
		constexpr std::uintptr_t kHatSourceMask = 0x379; // bit0 Hat, bit1 HideEar, bit3 Mask.
		constexpr auto           kBindRetry = std::chrono::milliseconds(250);
		constexpr auto           kReportInterval = std::chrono::seconds(1);
		constexpr const char*    kRequestPath = "Data/SFSE/Plugins/SuitProtocol/hair-hat-probe.txt";

		const char* ChannelName(std::uint32_t a_index)
		{
			const auto base = Util::GetStarfieldBase();
			if (!base || a_index >= HairHatProbe::kChannels) return "?";
			const auto* name = reinterpret_cast<const RE::BSFixedString*>(base + kChannelNamesRva + a_index * kChannelStride);
			const auto* text = name->c_str();
			return text ? text : "";
		}

		bool ContractVerified()
		{
			static const bool verified = [] {
				const auto base = Util::GetStarfieldBase();
				const auto vtable = REL::Relocation<std::uintptr_t>{ RE::VTABLE::BSFaceGenAnimationData[0] }.address();
				const bool ok = base && vtable == base + kFadVtableRva &&
					std::string_view{ ChannelName(HairHatProbe::kHat) } == "Hat" &&
					std::string_view{ ChannelName(HairHatProbe::kHideEar) } == "HideEar";
				REX::INFO("[HairHatProbe] contract {} (FAD vtable {:X}, channel 101 '{}', 102 '{}')",
					ok ? "verified" : "REJECTED", vtable, ChannelName(HairHatProbe::kHat), ChannelName(HairHatProbe::kHideEar));
				return ok;
			}();
			return verified;
		}

		bool IsFad(std::uintptr_t a_object)
		{
			std::uintptr_t vtable{};
			return a_object && Read::Pointer(a_object, vtable) && vtable == Util::GetStarfieldBase() + kFadVtableRva;
		}

		float* WeightArray(std::uintptr_t a_fad, std::uintptr_t a_array)
		{
			return reinterpret_cast<float*>(a_fad + a_array);
		}
	}

	// Request: <new positive id> <mode> <value> [arrays] [channel]
	//   0: restore   1 v: weight v now   3 s: ramp to 1 over s   4 s: ramp to 0, restore
	//   5: dump FAD location and nonzero channels   6 s: sample engine writes for s seconds
	// arrays: 1 = +0x18, 2 = +0x1B8, 3 = both (default). channel defaults to 101 (Hat).
	void HairHatProbe::Poll()
	{
		static auto next = std::chrono::steady_clock::now();
		const auto now = std::chrono::steady_clock::now();
		if (now < next) return;
		next = now + std::chrono::milliseconds(100);
		static std::uint64_t previous{};
		std::ifstream input(kRequestPath);
		std::uint64_t request{};
		int mode{};
		float value{};
		if (!(input >> request >> mode >> value) || request == previous || !std::isfinite(value)) return;
		previous = request;
		int arrays = 3;
		std::uint32_t channel = kHat;
		if (input >> arrays) input >> channel;
		REX::INFO("[HairHatProbe] request {} mode {} value {:.3f} arrays {} channel {}", request, mode, value, arrays, channel);
		if (mode == 1 || mode == 3) {
			if ((arrays & 3) == 0 || channel >= kChannels) return;
			UseChannels(arrays, { channel });
		}
		switch (mode) {
		case 0: Start(0.0F, 0.0F); break;
		case 1: Start(value, 0.0F); break;
		case 3: Start(1.0F, value); break;
		case 4: Start(0.0F, value); break;
		case 5: _dumpRequested = true; break;
		case 6:
			_sampleUntil = now + std::chrono::milliseconds(static_cast<int>(std::clamp(value, 0.5F, 30.0F) * 1000));
			_changesA.fill(0);
			_changesB.fill(0);
			_frames = 0;
			_havePrev = false;
			break;
		default: break;
		}
	}

	void HairHatProbe::SetTarget(float a_target, float a_seconds)
	{
		if (!std::isfinite(a_target) || !std::isfinite(a_seconds)) return;
		if (a_target <= 0.0F && !_active && !_written) return;
		if (_active && a_target == _target) return;
		REX::INFO("[HairHatProbe] cue target {:.2f} over {:.2f} s (from {:.3f})", a_target, a_seconds, CurrentAmount());
		UseChannels(3, { kHat, kHideEar });
		Start(a_target, a_seconds);
	}

	void HairHatProbe::UseChannels(int a_arrays, std::vector<std::uint32_t> a_channels)
	{
		if (a_arrays == _arrays && a_channels == _channels) return;
		if (_written) Restore(); // Never leave a channel the new set stops driving.
		_arrays = a_arrays;
		_channels = std::move(a_channels);
	}

	void HairHatProbe::Start(float a_target, float a_seconds)
	{
		_from = CurrentAmount();
		_start = std::chrono::steady_clock::now();
		_target = std::clamp(a_target, 0.0F, 1.0F);
		_seconds = std::max(0.0F, a_seconds);
		if (_seconds <= 0.0) _from = _target;
		_active = true;
	}

	void HairHatProbe::ResetForLoad()
	{
		_resetPending = true;
		_active = false;
		_from = _target = _amount = 0.0F;
	}

	float HairHatProbe::CurrentAmount()
	{
		if (_seconds <= 0.0) return _amount = _target;
		const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - _start).count();
		const auto t = static_cast<float>(std::clamp(elapsed / _seconds, 0.0, 1.0));
		return _amount = std::lerp(_from, _target, t * t * (3.0F - 2.0F * t));
	}

	bool HairHatProbe::Bind(const RE::NiPointer<RE::NiAVObject>& a_root)
	{
		if (!ContractVerified() || !a_root) return false;
		if (a_root == _root && IsFad(_fad)) {
			// Helmet/head-part changes can rebuild the facegen node and its FAD under
			// the same actor root; the old FAD stays valid memory but is no longer
			// driven or uploaded. Confirm the live owner slot still points here.
			std::uintptr_t live{};
			auto* face = a_root->GetObjectByName(RE::BSFixedString("BSFaceGenNiNodeSkinned"));
			if (face && Read::Pointer(reinterpret_cast<std::uintptr_t>(face) + kFadOwnerSlot, live) && live == _fad) return true;
			REX::INFO("[HairHatProbe] facegen FAD changed ({:X} -> {:X}); rebinding", _fad, live);
			_root.reset(); // Force the rescan below; never write the retired FAD.
		}
		static auto nextAttempt = std::chrono::steady_clock::time_point{};
		const auto now = std::chrono::steady_clock::now();
		if (a_root == _root && now < nextAttempt) return false;
		nextAttempt = now + kBindRetry;
		if (_written) REX::INFO("[HairHatProbe] FAD replaced while written; engine owns the new one");
		_written = _haveOriginal = _havePrev = false;
		_root = a_root;
		_fad = _fadOwner = 0;
		// Facegen subtree plus the root first; the whole actor (512-object cap) as fallback.
		std::vector<RE::NiPointer<RE::NiAVObject>> objects{ a_root };
		auto* face = a_root->GetObjectByName(RE::BSFixedString("BSFaceGenNiNodeSkinned"));
		std::vector<RE::NiPointer<RE::NiAVObject>> faceObjects;
		if (face && OSF::RE::CollectObjects(face, faceObjects)) objects.insert(objects.end(), faceObjects.begin(), faceObjects.end());
		std::vector<RE::NiPointer<RE::NiAVObject>> all;
		if (OSF::RE::CollectObjects(a_root.get(), all)) objects.insert(objects.end(), all.begin(), all.end());
		else REX::INFO("[HairHatProbe] whole-actor scan unavailable; searched root and facegen only");
		std::size_t found = 0;
		for (const auto& object : objects) {
			const auto address = reinterpret_cast<std::uintptr_t>(object.get());
			// FAD creation (0x140410DB0) stores the refcounted object at owner+0x180.
			std::uintptr_t owned{};
			if (Read::Pointer(address + kFadOwnerSlot, owned) && IsFad(owned) && owned != _fad) {
				++found;
				REX::INFO("[HairHatProbe] FAD {:X} at '{}'+0x180", owned, object->name.c_str());
				if (!_fad) {
					_fad = owned;
					_fadOwner = address;
				}
			}
			std::uintptr_t container{}, array{};
			std::uint32_t count{};
			if (!Read::Pointer(address + kExtraContainer, container) || !container ||
				!Read::U32(container, count) || !Read::Pointer(container + 8, array) || !array) continue;
			for (std::uint32_t i = 0; i < std::min(count, kMaxExtra); ++i) {
				std::uintptr_t extra{};
				if (!Read::Pointer(array + i * 8, extra) || !IsFad(extra) || extra == _fad) continue;
				++found;
				REX::INFO("[HairHatProbe] FAD {:X} on '{}' (extra {}/{})", extra, object->name.c_str(), i, count);
				if (!_fad) {
					_fad = extra;
					_fadOwner = address;
				}
			}
		}
		REX::INFO("[HairHatProbe] scanned {} objects, {} FAD found", objects.size(), found);
		return _fad != 0;
	}

	void HairHatProbe::Dump() const
	{
		const auto* a = WeightArray(_fad, kWeightsA);
		const auto* b = WeightArray(_fad, kWeightsB);
		std::string nonzero;
		for (std::uint32_t i = 0; i < kChannels; ++i) {
			if (a[i] != 0.0F || b[i] != 0.0F) nonzero += std::format(" {}:{}={:.3f}/{:.3f}", i, ChannelName(i), a[i], b[i]);
		}
		REX::INFO("[HairHatProbe] FAD {:X} Hat {:.3f}/{:.3f} HideEar {:.3f}/{:.3f}; nonzero (A/B):{}",
			_fad, a[kHat], b[kHat], a[kHideEar], b[kHideEar], nonzero.empty() ? " none" : nonzero);
		std::string tail;
		for (std::uintptr_t off = 0x358; off < 0x3D0; off += 8) {
			std::uintptr_t value{};
			tail += Read::Pointer(_fad + off, value) ? std::format(" +{:X}={:X}", off, value) : std::format(" +{:X}=?", off);
		}
		REX::INFO("[HairHatProbe] FAD tail:{}", tail);
	}

	void HairHatProbe::Sample()
	{
		const auto* a = WeightArray(_fad, kWeightsA);
		const auto* b = WeightArray(_fad, kWeightsB);
		if (_havePrev) {
			for (std::uint32_t i = 0; i < kChannels; ++i) {
				_changesA[i] += a[i] != _prevA[i] ? 1 : 0;
				_changesB[i] += b[i] != _prevB[i] ? 1 : 0;
			}
			++_frames;
		}
		std::copy_n(a, kChannels, _prevA.begin());
		std::copy_n(b, kChannels, _prevB.begin());
		_havePrev = true;
	}

	void HairHatProbe::Write(float a_amount)
	{
		auto* a = WeightArray(_fad, kWeightsA);
		auto* b = WeightArray(_fad, kWeightsB);
		if (!_haveOriginal) {
			_originals.clear();
			for (const auto ch : _channels) _originals.emplace_back(a[ch], b[ch]);
			_haveOriginal = true;
		}
		if (_written) {
			const auto ch = _channels.front();
			const bool kept = (!(_arrays & 1) || a[ch] == _writtenValue) && (!(_arrays & 2) || b[ch] == _writtenValue);
			++(kept ? _persisted : _overwritten);
		}
		for (const auto ch : _channels) {
			if (_arrays & 1) a[ch] = a_amount;
			if (_arrays & 2) b[ch] = a_amount;
		}
		_writtenValue = a_amount;
		_written = true;
	}

	void HairHatProbe::Restore()
	{
		if (!_written || !IsFad(_fad)) {
			_written = _haveOriginal = false;
			return;
		}
		// Hat/HideEar/Mask are derived from the hat-source mask (recompute ID69535):
		// restore what the engine would write now, not a value captured while a
		// helmet or hat was worn. Other channels get their captured values back.
		std::uint8_t mask{};
		std::uint16_t raw{};
		const bool haveMask = Read::U16(_fad + kHatSourceMask, raw);
		mask = static_cast<std::uint8_t>(raw & 0xFF);
		for (std::size_t i = 0; i < _channels.size() && i < _originals.size(); ++i) {
			const auto ch = _channels[i];
			auto [a, b] = _originals[i];
			if (haveMask && ch >= kHat && ch <= kHat + 2) {
				constexpr std::uint8_t kBits[] = { 1, 2, 8 }; // Hat, HideEar, Mask.
				a = b = (mask & kBits[ch - kHat]) ? 1.0F : 0.0F;
			}
			if (_arrays & 1) WeightArray(_fad, kWeightsA)[ch] = a;
			if (_arrays & 2) WeightArray(_fad, kWeightsB)[ch] = b;
			REX::INFO("[HairHatProbe] restored channel {} '{}' to {:.3f}/{:.3f}", ch, ChannelName(ch), a, b);
		}
		_written = _haveOriginal = false;
	}

	void HairHatProbe::Tick(const RE::NiPointer<RE::NiAVObject>& a_root)
	{
		if (_resetPending) {
			_resetPending = false;
			if (_written) REX::INFO("[HairHatProbe] load discarded Hat write without restoring the retired FAD");
			_written = _haveOriginal = _havePrev = false;
			_root.reset();
			_fad = _fadOwner = 0;
		}
		const auto now = std::chrono::steady_clock::now();
		const bool sampling = now < _sampleUntil;
		if (!_active && !_written && !_dumpRequested && !sampling && _frames == 0) return;
		if (!Bind(a_root)) {
			static bool logged = false;
			if (!logged) REX::WARN("[HairHatProbe] player FAD unavailable or unverified");
			logged = true;
			return;
		}
		if (_dumpRequested) {
			_dumpRequested = false;
			Dump();
		}
		if (sampling) Sample();  // Before our write: measures the engine's own changes.
		if (_active) {
			const float amount = CurrentAmount();
			if (amount <= 0.0F && _target <= 0.0F && (_seconds <= 0.0 || amount == _target)) {
				Restore();
				_active = false;
			} else {
				Write(amount);
			}
		}

		if (!sampling && _frames) {
			std::string changed;
			std::size_t channels = 0;
			for (std::uint32_t i = 0; i < kChannels; ++i) {
				if (!_changesA[i] && !_changesB[i]) continue;
				++channels;
				changed += std::format(" {}:{}={}/{}", i, ChannelName(i), _changesA[i], _changesB[i]);
			}
			REX::INFO("[HairHatProbe] sample over {} frames: {} channels changed (A/B frame counts):{}",
				_frames, channels, changed.empty() ? " none" : changed);
			_frames = 0;
		}
		if (now < _nextReport || !_written) return;
		_nextReport = now + kReportInterval;
		const auto* a = WeightArray(_fad, kWeightsA);
		const auto* b = WeightArray(_fad, kWeightsB);
		std::string values;
		for (const auto ch : _channels) values += std::format(" {}={:.3f}/{:.3f}", ChannelName(ch), a[ch], b[ch]);
		REX::INFO("[HairHatProbe] amount {:.3f}{} frames persisted {} overwritten {}",
			_amount, values, _persisted, _overwritten);
		_persisted = _overwritten = 0;
	}
}

#endif
