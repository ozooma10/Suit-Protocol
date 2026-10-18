#include "Integration/HairCompression.h"

#include "REL/THook.h"
#include "Util/SceneGraphRead.h"
#include "Util/StarfieldRuntime.h"

extern "C"
{
	std::uintptr_t SuitHairNativeRecompute{};
	void SuitHairRecomputeThunk(void*);
}

namespace
{
	namespace Read = OSF::RE::GraphRead;
	constexpr std::uintptr_t kOwnerSlot = 0x180;
	constexpr std::uintptr_t kFadVtableRva = 0x4C0A200;
	constexpr std::uintptr_t kWeightsA = 0x18, kWeightsB = 0x1B8;
	constexpr std::size_t kHat = 101, kHideEar = 102;
	constexpr std::uintptr_t kDirty = 0x378;

	// No native calls or refcount releases while holding this lock. The producer
	// already holds the engine's FAD lock; publishers never acquire that lock.
	std::mutex g_lock;
	std::atomic<std::uintptr_t> g_target{};
	float g_amount{}, g_appliedAmount{};
	float g_nativeHat{}, g_nativeEar{}, g_outputHat{}, g_outputEar{};
	std::uint64_t g_applications{};
	bool g_ready{};
	using Hook = REL::THook<void(void*)>;
	std::array<std::optional<Hook>, 5> g_hooks;

	double Now()
	{
		return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
	}

	void Withdraw()
	{
		std::scoped_lock lock(g_lock);
		g_target.store(0, std::memory_order_release);
		g_amount = g_appliedAmount = 0.0F;
		g_applications = 0;
	}

	bool Prefix(std::uintptr_t fn, std::initializer_list<std::uint8_t> bytes)
	{
		return Util::IsReadableRange(fn, bytes.size()) &&
			std::equal(bytes.begin(), bytes.end(), reinterpret_cast<const std::uint8_t*>(fn));
	}
}

// Called only at the five native recompute call sites, inside their existing
// FAD lock, after vanilla has produced Hat/HideEar/Mask. The live argument owns
// the write lifetime. No cached pointer is dereferenced on this worker path.
extern "C" void SuitHairApply(void* fad) noexcept
{
	const auto address = reinterpret_cast<std::uintptr_t>(fad);
	if (address != g_target.load(std::memory_order_acquire)) return;
	std::scoped_lock lock(g_lock);
	if (address != g_target.load(std::memory_order_relaxed)) return;
	const auto* native = reinterpret_cast<const float*>(address + kWeightsA);
	g_nativeHat = native[kHat];
	g_nativeEar = native[kHideEar];
	for (const auto offset : { kWeightsA, kWeightsB }) {
		auto* weights = reinterpret_cast<float*>(address + offset);
		weights[kHat] = SuitProtocol::CompressedHairWeight(weights[kHat], g_amount);
		weights[kHideEar] = SuitProtocol::CompressedHairWeight(weights[kHideEar], g_amount);
	}
	g_outputHat = native[kHat];
	g_outputEar = native[kHideEar];
	// Native source changes dirty this byte too. Include the zero/release pass so
	// a motionless face uploads the restored shape even when the source bits agree.
	*reinterpret_cast<std::uint8_t*>(address + kDirty) = 1;
	g_appliedAmount = g_amount;
	++g_applications;
}

namespace SuitProtocol
{
	bool HairCompression::Install()
	{
		const auto base = Util::GetStarfieldBase();
		const auto native = REL::Relocation<std::uintptr_t>{ REL::ID(69535) }.address();
		const auto vtable = REL::Relocation<std::uintptr_t>{ RE::VTABLE::BSFaceGenAnimationData[0] }.address();
		const auto names = REL::Relocation<std::uintptr_t>{ REL::ID(930506) }.address();
		if (!base || native != base + 0xD86D70 || vtable != base + kFadVtableRva ||
			names != base + 0x5F8D5E0 ||
			!Prefix(native, { 0x48,0x83,0xEC,0x28,0x0F,0xB6,0x91,0x79,0x03,0x00,0x00 })) {
			REX::WARN("[HairCompression] native contract rejected; compression disabled");
			return false;
		}
		// All direct callers on 1.16.244. Each holds FAD+3A4 while recomputing.
		// See rendering.perf_morph_hat and the retained caller disassembly.
		struct Site { std::uint64_t id; std::uintptr_t rva; std::ptrdiff_t offset; };
		constexpr std::array sites{
			Site{69533, 0xD85C90, 0x946}, Site{69534, 0xD86CC0, 0x48},
			Site{100886, 0x191EC00, 0x2BC}, Site{102386, 0x19FA210, 0x45},
			Site{102387, 0x19FA2B0, 0x65}
		};
		for (const auto& site : sites) {
			const auto fn = REL::Relocation<std::uintptr_t>{ REL::ID(site.id) }.address();
			const auto call = fn + site.offset;
			if (fn != base + site.rva || !Prefix(call, { 0xE8 }) ||
				call + 5 + *reinterpret_cast<const std::int32_t*>(call + 1) != native) {
				REX::WARN("[HairCompression] recompute caller {} rejected; compression disabled", site.id);
				return false;
			}
		}
		SuitHairNativeRecompute = native;
		for (std::size_t i = 0; i < sites.size(); ++i) {
			g_hooks[i].emplace("[Suit] Hair recompute", REL::ID(sites[i].id), sites[i].offset, &SuitHairRecomputeThunk);
			if (!g_hooks[i]->Init()) return false;
		}
		for (auto& hook : g_hooks) {
			if (!hook->Enable()) {
				for (auto& enabled : g_hooks) if (enabled->GetEnabled()) enabled->Disable();
				return false;
			}
		}
		g_ready = true;
		REX::INFO("[HairCompression] installed all five locked native recompute callers");
		return true;
	}

	void HairCompression::SetTarget(float target, float seconds)
	{
		if (!g_ready || (target <= 0.0F && !HasWork())) return;
		_state.Set(target, seconds, Now());
		REX::INFO("[HairCompression] cue target {:.2f} over {:.2f} s", target, seconds);
		float applied{}, nativeHat{}, nativeEar{}, outputHat{}, outputEar{};
		std::uint64_t applications{};
		{
			std::scoped_lock lock(g_lock);
			applications = g_applications;
			applied = g_appliedAmount;
			nativeHat = g_nativeHat;
			nativeEar = g_nativeEar;
			outputHat = g_outputHat;
			outputEar = g_outputEar;
		}
		if (applications) REX::INFO("[HairCompression] native readback: {} applications, amount {:.3f}, Hat {:.3f}->{:.3f}, HideEar {:.3f}->{:.3f}",
			applications, applied, nativeHat, outputHat, nativeEar, outputEar);
	}

	void HairCompression::ResetForLoad()
	{
		Withdraw(); // Revokes the worker snapshot without touching retired engine data.
		_state.Reset();
		_resetPending = true;
	}

	void HairCompression::Unbind()
	{
		Withdraw();
		_fad.reset(); // Strong reference prevents address reuse while published.
	}

	void HairCompression::Tick(const RE::NiPointer<RE::NiAVObject>& root)
	{
		if (_resetPending) {
			Unbind();
			_resetPending = false;
		}
		if (!_state.Active()) return;
		const auto amount = _state.Value(Now());
		std::uintptr_t live{}, type{};
		auto* face = root ? root->GetObjectByName(RE::BSFixedString("BSFaceGenNiNodeSkinned")) : nullptr;
		if (!face || !Read::Pointer(reinterpret_cast<std::uintptr_t>(face), type) ||
			type != REL::Relocation<std::uintptr_t>{ RE::VTABLE::BSFaceGenNiNode[0] }.address() ||
			!Read::Pointer(reinterpret_cast<std::uintptr_t>(face) + kOwnerSlot, live) || !live ||
			!Read::Pointer(live, type) || type != Util::GetStarfieldBase() + kFadVtableRva) {
			Unbind();
			if (amount <= 0.0F) _state.Reset();
			return;
		}
		if (live != reinterpret_cast<std::uintptr_t>(_fad.get())) {
			Unbind();
			_fad.reset(reinterpret_cast<RE::NiRefObject*>(live));
			REX::INFO("[HairCompression] bound live face data {:X}", live);
		}
		bool released = false;
		std::uint64_t applications{};
		{
			std::scoped_lock lock(g_lock);
			// Keep zero published until the native producer acknowledges restoration.
			released = amount == 0.0F && g_amount == 0.0F && g_appliedAmount == 0.0F && g_applications != 0;
			applications = g_applications;
			g_amount = amount;
			g_target.store(live, std::memory_order_release);
		}
		if (released) {
			REX::INFO("[HairCompression] native restore acknowledged after {} applications", applications);
			Unbind();
			_state.Reset();
		}
	}
}
