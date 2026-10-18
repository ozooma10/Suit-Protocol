#include "Integration/HairCompressProbe.h"

#ifdef SUIT_PROTOCOL_HAIR_COMPRESS_PROBE

#include "Core/HairGeometryNames.h"
#include "Util/SceneGraph.h"
#include "Util/SceneGraphRead.h"
#include "RE/B/BGSModelNode.h"
#include "RE/B/BSFadeNode.h"

namespace SuitProtocol
{
	namespace
	{
		namespace Read = OSF::RE::GraphRead;

		// 1.16.244: NiAVObject flags bit 14 marks a BSFadeNode (rendering.hair_model_fade).
		constexpr std::uint64_t  kFadeNodeFlag = 1ULL << 14;
		// BGSModelNode+0x78 u16: element count of rig->local/world (OSF Animation Graph.cpp).
		constexpr std::uintptr_t kRigBoneCount = 0x78;
		// Bounded raw scans used only to locate the skin instance and its bone array.
		constexpr std::uintptr_t kGeometryScanBytes = 0x220;
		constexpr std::uintptr_t kSkinScanBytes = 0x80;
		constexpr std::size_t    kMaxSkinBones = 96;
		constexpr auto           kReportInterval = std::chrono::seconds(1);
		constexpr const char*    kRequestPath = "Data/SFSE/Plugins/SuitProtocol/hair-compress-probe.txt";

		// Scalp bones of vanilla *_facebones.nif hair. Scale multiplier at full compression.
		// Crown and back carry the volume; the forehead and temples also carry the
		// hairline, brows and skin, which recede visibly below about 0.9.
		const std::vector<std::pair<std::string, float>> kDefaultProfile{
			{ "faceBone_C_HeadTop", 0.75F },
			{ "faceBone_C_HeadBack", 0.83F },
			{ "faceBone_C_HeadFore1", 0.95F },
			{ "faceBone_L_Temple", 0.98F },
			{ "faceBone_R_Temple", 0.98F },
		};

		std::string Lower(std::string_view a_text)
		{
			std::string result{ a_text };
			for (auto& c : result) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
			return result;
		}

		const char* NameOf(const RE::NiAVObject* a_object)
		{
			const auto* name = a_object ? a_object->name.c_str() : nullptr;
			return name ? name : "";
		}
	}

	// Request: <new positive id> <mode> <value> [<bone> <scale>]...
	//   0: restore rest pose now      1 v: compression amount v (0..1) now
	//   3 s: ramp to 1 over s seconds 4 s: ramp to 0 over s seconds, then restore
	//   5: dump scalp faceBones and the bones each facegen geometry is skinned to
	// Trailing bone/scale pairs replace the bone profile (scale at amount 1).
	void HairCompressProbe::Poll()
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
		std::vector<std::pair<std::string, float>> profile;
		std::string bone;
		float scale{};
		while (input >> bone >> scale) {
			if (std::isfinite(scale) && scale > 0.0F) profile.emplace_back(bone, scale);
		}
		REX::INFO("[HairCompressProbe] request {} mode {} value {:.3f} profile bones {}", request, mode, value, profile.size());
		if (!profile.empty()) {
			_profile = std::move(profile);
			_modelNode = nullptr; // Rebind next tick: restore old bones, then match the new profile.
		}
		switch (mode) {
		case 0: Start(0.0F, 0.0F); break;
		case 1: Start(value, 0.0F); break;
		case 3: Start(1.0F, value); break;
		case 4: Start(0.0F, value); break;
		case 5: _dumpRequested = true; break;
		default: break;
		}
	}

	void HairCompressProbe::SetTarget(float a_target, float a_seconds)
	{
		if (!std::isfinite(a_target) || !std::isfinite(a_seconds)) return;
		const bool written = std::ranges::any_of(_bones, [](const Bone& b) { return b.haveWritten; });
		if (a_target <= 0.0F && !_active && !written) return; // Already relaxed.
		if (_active && a_target == _target) return;            // Cue repeats an in-flight ease.
		REX::INFO("[HairCompressProbe] cue target {:.2f} over {:.2f} s (from {:.3f})", a_target, a_seconds, CurrentAmount());
		Start(a_target, a_seconds);
	}

	void HairCompressProbe::Start(float a_target, float a_seconds)
	{
		_from = CurrentAmount();
		_start = std::chrono::steady_clock::now();
		_target = std::clamp(a_target, 0.0F, 1.0F);
		_seconds = std::max(0.0F, a_seconds);
		if (_seconds <= 0.0) _from = _target;
		_active = true;
	}

	void HairCompressProbe::ResetForLoad()
	{
		_resetPending = true;
		_active = false;
		_from = _target = _amount = 0.0F;
	}

	float HairCompressProbe::CurrentAmount()
	{
		if (_seconds <= 0.0) return _amount = _target;
		const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - _start).count();
		const auto t = static_cast<float>(std::clamp(elapsed / _seconds, 0.0, 1.0));
		const float eased = t * t * (3.0F - 2.0F * t);
		return _amount = std::lerp(_from, _target, eased);
	}

	bool HairCompressProbe::Bind(const RE::NiPointer<RE::NiAVObject>& a_root)
	{
		if (!a_root || (a_root->flags & kFadeNodeFlag) == 0) return false;
		auto* modelNode = static_cast<RE::BSFadeNode*>(a_root.get())->bgsModelNode.get();
		std::uintptr_t vtable{};
		static const auto modelVtable = REL::Relocation<std::uintptr_t>{ RE::BGSModelNode::VTABLE[0] }.address();
		if (!modelNode || !Read::Pointer(reinterpret_cast<std::uintptr_t>(modelNode), vtable) || vtable != modelVtable) return false;
		auto* rig = modelNode->rig;
		if (!rig || !rig->local || !rig->local->data || !rig->world || !rig->world->data) return false;
		std::uint16_t count{};
		if (!Read::U16(reinterpret_cast<std::uintptr_t>(modelNode) + kRigBoneCount, count) || count == 0) return false;

		const bool same = a_root == _root && modelNode == _modelNode && rig->local->data == _localData &&
			rig->world->data == _worldData && count == _rigCount;
		if (same) return true;
		if (a_root == _root && _localData == rig->local->data && _rigCount == count) {
			RestoreRest(); // Same live rig, new profile: put the old bones back first.
		} else if (std::ranges::any_of(_bones, [](const Bone& b) { return b.haveWritten; })) {
			REX::INFO("[HairCompressProbe] rig replaced while compressed; engine owns the new rig");
		}

		_root = a_root;
		_modelNode = modelNode;
		_localData = rig->local->data;
		_worldData = rig->world->data;
		_rigCount = count;
		_bones.clear();
		const auto& profile = _profile.empty() ? kDefaultProfile : _profile;
		for (std::uint32_t i = 0; i < modelNode->nodes.size(); ++i) {
			const auto& entry = modelNode->nodes[i];
			if (!entry.node || entry.rigIndex >= count) continue;
			const auto name = Lower(NameOf(entry.node));
			const auto match = std::ranges::find_if(profile, [&](const auto& p) { return Lower(p.first) == name; });
			if (match == profile.end()) continue;
			Bone bone{ .name = NameOf(entry.node), .fullScale = match->second, .rigIndex = entry.rigIndex, .node = entry.node };
			bone.rest = _localData[bone.rigIndex];
			bone.restWorldScale = _worldData[bone.rigIndex].scale;
			_bones.push_back(std::move(bone));
		}
		REX::INFO("[HairCompressProbe] bound rig: {} rig bones, {} nodes, {}/{} profile bones matched",
			count, modelNode->nodes.size(), _bones.size(), profile.size());
		for (const auto& b : _bones) {
			const auto& w = _worldData[b.rigIndex];
			REX::INFO("[HairCompressProbe]   '{}' rig {} local T ({:.4f}, {:.4f}, {:.4f}) S {:.4f} world T ({:.4f}, {:.4f}, {:.4f}) S {:.4f} full {:.3f}",
				b.name, b.rigIndex, b.rest.translate.x, b.rest.translate.y, b.rest.translate.z, b.rest.scale,
				w.translate.x, w.translate.y, w.translate.z, w.scale, b.fullScale);
		}
		return true;
	}

	void HairCompressProbe::DumpSkins(const RE::NiPointer<RE::NiAVObject>& a_root) const
	{
		std::unordered_map<std::uintptr_t, std::pair<std::string, std::uint16_t>> rigNodes;
		std::size_t faceBones = 0;
		for (std::uint32_t i = 0; i < _modelNode->nodes.size(); ++i) {
			const auto& entry = _modelNode->nodes[i];
			if (!entry.node) continue;
			rigNodes.emplace(reinterpret_cast<std::uintptr_t>(entry.node), std::pair{ std::string{ NameOf(entry.node) }, entry.rigIndex });
			if (Lower(NameOf(entry.node)).starts_with("facebone")) {
				REX::INFO("[HairCompressProbe] rig faceBone '{}' rig {}", NameOf(entry.node), entry.rigIndex);
				++faceBones;
			}
		}
		REX::INFO("[HairCompressProbe] {} faceBone nodes in the actor rig", faceBones);

		auto* face = a_root->GetObjectByName(RE::BSFixedString("BSFaceGenNiNodeSkinned"));
		std::vector<RE::NiPointer<RE::NiAVObject>> objects;
		if (!face || !OSF::RE::CollectObjects(face, objects)) {
			REX::INFO("[HairCompressProbe] no facegen node to dump");
			return;
		}
		static const auto skinVtable = REL::Relocation<std::uintptr_t>{ RE::VTABLE::BSSkin__Instance[0] }.address();
		for (const auto& object : objects) {
			if (object.get() == face) continue;
			const auto address = reinterpret_cast<std::uintptr_t>(object.get());
			std::uintptr_t skin{}, skinOffset{};
			for (std::uintptr_t off = 0; off < kGeometryScanBytes && !skin; off += 8) {
				std::uintptr_t candidate{}, vtable{};
				if (Read::Pointer(address + off, candidate) && candidate &&
					Read::Pointer(candidate, vtable) && vtable == skinVtable) {
					skin = candidate;
					skinOffset = off;
				}
			}
			const bool hair = IsScalpHairGeometry(NameOf(object.get()));
			if (!skin) {
				REX::INFO("[HairCompressProbe] geometry '{}'{}: no BSSkin::Instance found", NameOf(object.get()), hair ? " [scalp]" : "");
				continue;
			}
			// Longest run of actor-rig node pointers starting at any qword of the instance.
			std::uintptr_t bestOffset{};
			std::vector<std::uintptr_t> best;
			for (std::uintptr_t off = 0; off < kSkinScanBytes; off += 8) {
				std::uintptr_t array{};
				if (!Read::Pointer(skin + off, array) || !array) continue;
				std::vector<std::uintptr_t> run;
				for (std::size_t i = 0; i < kMaxSkinBones; ++i) {
					std::uintptr_t node{};
					if (!Read::Pointer(array + i * 8, node) || !rigNodes.contains(node)) break;
					run.push_back(node);
				}
				if (run.size() > best.size()) {
					best = std::move(run);
					bestOffset = off;
				}
			}
			std::string bones;
			bool usesProfile = false;
			for (const auto node : best) {
				const auto& [name, rigIndex] = rigNodes.at(node);
				bones += std::format("{}{}#{}", bones.empty() ? "" : ", ", name, rigIndex);
				usesProfile |= std::ranges::any_of(_bones, [&](const Bone& b) { return b.node == reinterpret_cast<RE::NiAVObject*>(node); });
			}
			REX::INFO("[HairCompressProbe] geometry '{}'{}: skin {:X} at +{:X}, bones at skin+{:X} ({}): {}{}",
				NameOf(object.get()), hair ? " [scalp]" : "", skin, skinOffset, bestOffset, best.size(),
				bones.empty() ? "<no actor-rig node array found>" : bones, usesProfile ? " [profile bone]" : "");
			if (best.empty()) {
				std::string raw;
				for (std::uintptr_t off = 0; off < kSkinScanBytes; off += 8) {
					std::uintptr_t value{};
					raw += Read::Pointer(skin + off, value) ? std::format(" +{:X}={:X}", off, value) : std::format(" +{:X}=?", off);
				}
				REX::INFO("[HairCompressProbe]   skin qwords:{}", raw);
			}
		}
	}

	void HairCompressProbe::Write(float a_amount)
	{
		for (auto& bone : _bones) {
			auto& slot = _localData[bone.rigIndex];
			if (bone.haveWritten) {
				if (std::memcmp(&slot, &bone.written, sizeof(RE::NiTransform)) == 0) {
					++bone.persisted;
				} else {
					++bone.overwritten;
					bone.rest = slot; // The engine posed this bone again; compress its pose.
				}
			} else {
				bone.rest = slot;
			}
			auto out = bone.rest;
			out.scale = bone.rest.scale * std::lerp(1.0F, bone.fullScale, a_amount);
			slot = out;
			bone.node->local = out;
			bone.written = out;
			bone.haveWritten = true;
		}
	}

	void HairCompressProbe::RestoreRest()
	{
		std::size_t restored = 0;
		for (auto& bone : _bones) {
			if (!bone.haveWritten) continue;
			_localData[bone.rigIndex] = bone.rest;
			bone.node->local = bone.rest;
			bone.haveWritten = false;
			++restored;
		}
		if (restored) REX::INFO("[HairCompressProbe] restored {} bones to rest", restored);
	}

	void HairCompressProbe::Release()
	{
		_bones.clear();
		_root.reset();
		_modelNode = nullptr;
		_localData = _worldData = nullptr;
		_rigCount = 0;
	}

	void HairCompressProbe::Tick(const RE::NiPointer<RE::NiAVObject>& a_root)
	{
		if (_resetPending) {
			_resetPending = false;
			if (std::ranges::any_of(_bones, [](const Bone& b) { return b.haveWritten; })) {
				REX::INFO("[HairCompressProbe] load discarded compressed bones without writes");
			}
			Release(); // Retired world: never write the old rig.
		}
		const bool written = std::ranges::any_of(_bones, [](const Bone& b) { return b.haveWritten; });
		if (!_active && !_dumpRequested && !written) return;
		if (!Bind(a_root)) {
			static bool logged = false;
			if (!logged) REX::WARN("[HairCompressProbe] player rig unavailable or unverified");
			logged = true;
			return;
		}
		if (_dumpRequested) {
			_dumpRequested = false;
			DumpSkins(a_root);
		}
		const float amount = CurrentAmount();
		const bool settled = _seconds <= 0.0 || amount == _target;
		if (amount <= 0.0F && _target <= 0.0F && settled) {
			RestoreRest();
			_active = false;
		} else {
			Write(amount);
		}

		const auto now = std::chrono::steady_clock::now();
		if (now < _nextReport) return;
		_nextReport = now + kReportInterval;
		for (auto& b : _bones) {
			if (!b.persisted && !b.overwritten) continue;
			const auto& w = _worldData[b.rigIndex];
			REX::INFO("[HairCompressProbe] amount {:.3f} '{}' local S {:.4f} world S {:.4f} (rest {:.4f}) frames persisted {} overwritten {}",
				amount, b.name, _localData[b.rigIndex].scale, w.scale, b.restWorldScale, b.persisted, b.overwritten);
			b.persisted = b.overwritten = 0;
		}
	}
}

#endif
