#pragma once

// Copy of OSF Animation's public ABI v1.3 consumer surface. This header links
// nothing and discovers OSF Animation.dll at runtime.

#include "RE/Starfield.h"
#include "REX/W32/KERNEL32.h"

#include <cstdint>

namespace OSF::API
{
	inline constexpr std::uint32_t kOSFSceneAPIVersion = (1u << 16) | 3u;
	inline constexpr const wchar_t* kOSFModuleName = L"OSF Animation.dll";
	inline constexpr const char* kRequestExportName = "OSF_RequestSceneAPI";

	struct OSFStartOptions
	{
		std::uint32_t size = sizeof(OSFStartOptions);
		std::int32_t stripMode = -1;
		std::int32_t lockPlayerMode = -1;
		std::int32_t playerControlMode = -1;
		std::int32_t fadeMode = -1;
		char camera[64] = {};
		float loopScale = 1.0f;
		float speed = 1.0f;
		float blendIn = 0.4f;
		std::int32_t startStage = 0;
		bool hasAnchor = false;
		float anchorX = 0.0f;
		float anchorY = 0.0f;
		float anchorZ = 0.0f;
		float anchorHeadingRad = 0.0f;
		RE::TESObjectREFR* anchorRef = nullptr;
		std::int32_t inPlaceMode = -1;
	};

	namespace SceneEventType
	{
		inline constexpr std::int32_t kNodeEnter = 0x01;
		inline constexpr std::int32_t kNodeExit = 0x02;
		inline constexpr std::int32_t kCue = 0x04;
		inline constexpr std::int32_t kAction = 0x08;
		inline constexpr std::int32_t kSceneEnd = 0x10;
		inline constexpr std::int32_t kSceneBegin = 0x20;
		inline constexpr std::int32_t kAll = 0xFFFF;
	}

	struct OSFSceneEvent
	{
		std::uint32_t size = sizeof(OSFSceneEvent);
		std::int32_t sceneHandle = 0;
		std::int32_t eventType = 0;
		const char* node = "";
		const char* edge = "";
		const char* cue = "";
		const char* actionType = "";
		RE::Actor* actor = nullptr;
		const char* role = "";
		std::int32_t loopIndex = -1;
		float time = -1.0f;
		const char* anchor = "";
		std::int32_t result = 0;
	};

	using OSFSceneEventCallback = void (*)(
		const OSFSceneEvent* a_event, void* a_context);

	struct IOSFSceneAPI
	{
		virtual std::uint32_t GetInterfaceVersion() = 0;
		virtual void GetPluginVersion(
			std::uint32_t&, std::uint32_t&, std::uint32_t&) = 0;
		virtual bool IsReady() = 0;
		virtual std::int32_t StartScene(
			RE::Actor* const*, std::uint32_t, const char*, const OSFStartOptions&) = 0;
		virtual std::int32_t StartSceneRoles(
			RE::Actor* const*, std::uint32_t, const char*, const char* const*,
			std::uint32_t, const OSFStartOptions&) = 0;
		virtual std::int32_t StartSceneFiles(
			RE::Actor* const*, const char* const*, std::uint32_t, const OSFStartOptions&) = 0;
		virtual bool StopScene(std::int32_t) = 0;
		virtual bool StopSceneForActor(RE::Actor*) = 0;
		virtual bool SetStage(std::int32_t, std::int32_t) = 0;
		virtual bool Advance(std::int32_t) = 0;
		virtual bool Navigate(std::int32_t, const char*) = 0;
		virtual bool Play(RE::Actor*, const char*, const char*) = 0;
		virtual bool Stop(RE::Actor*) = 0;
		virtual bool SetSpeed(RE::Actor*, float) = 0;
		virtual float GetSpeed(RE::Actor*) = 0;
		virtual bool IsPlaying(RE::Actor*) = 0;
		virtual std::int32_t GetSceneForActor(RE::Actor*) = 0;
		virtual std::int32_t GetSceneStage(std::int32_t) = 0;
		virtual std::uint32_t GetSceneParticipants(
			std::int32_t, RE::Actor**, std::uint32_t) = 0;
		virtual std::uint64_t RegisterSceneEventCallback(
			OSFSceneEventCallback, void*, std::int32_t = 0,
			std::int32_t = SceneEventType::kAll) = 0;
		virtual bool UnregisterSceneEventCallback(std::uint64_t) = 0;

	protected:
		~IOSFSceneAPI() = default;
	};

	using RequestSceneAPI_t = IOSFSceneAPI* (*)(std::uint32_t);

	inline IOSFSceneAPI* RequestSceneAPI(
		std::uint32_t a_version = kOSFSceneAPIVersion) noexcept
	{
		const auto module = REX::W32::GetModuleHandleW(kOSFModuleName);
		if (!module) {
			return nullptr;
		}
		const auto request = reinterpret_cast<RequestSceneAPI_t>(
			REX::W32::GetProcAddress(module, kRequestExportName));
		return request ? request(a_version) : nullptr;
	}
}

