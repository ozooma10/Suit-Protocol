#include "Core/ProceduralSpring.h"

#include <algorithm>
#include <cmath>

namespace SuitProtocol
{
	namespace
	{
		constexpr float kDegreesToRadians = 0.01745329251994329577F;
		constexpr float kMinimumDeltaSeconds = 0.0001F;
		constexpr float kMaximumIntegrationStep = 1.0F / 120.0F;

		[[nodiscard]] bool IsFinite(SpringPoint a_point) noexcept
		{
			return std::isfinite(a_point.x) &&
			       std::isfinite(a_point.y) &&
			       std::isfinite(a_point.z);
		}

		[[nodiscard]] float Length(SpringPoint a_point) noexcept
		{
			return std::sqrt(
				a_point.x * a_point.x +
				a_point.y * a_point.y +
				a_point.z * a_point.z);
		}

		void ClampCone(SpringAngles& a_value, float a_limit) noexcept
		{
			const float length = std::hypot(a_value.xRadians, a_value.yRadians);
			if (length > a_limit && length > 0.0F) {
				const float scale = a_limit / length;
				a_value.xRadians *= scale;
				a_value.yRadians *= scale;
			}
		}

		void RemoveOutwardVelocity(
			const SpringAngles& a_angle,
			SpringAngles& a_velocity,
			float a_limit) noexcept
		{
			const float length = std::hypot(
				a_angle.xRadians, a_angle.yRadians);
			if (length < a_limit - 1.0e-5F || length <= 0.0F) {
				return;
			}
			const float outward =
				(a_velocity.xRadians * a_angle.xRadians +
				 a_velocity.yRadians * a_angle.yRadians) /
				length;
			if (outward > 0.0F) {
				a_velocity.xRadians -= outward * a_angle.xRadians / length;
				a_velocity.yRadians -= outward * a_angle.yRadians / length;
			}
		}
	}

	void ProceduralSpring::Reset() noexcept
	{
		_previousPosition = {};
		_previousVelocity = {};
		_filteredTarget = {};
		_angles = {};
		_angularVelocity = {};
		_initialized = false;
	}

	SpringAngles ProceduralSpring::Update(
		float a_deltaSeconds,
		SpringPoint a_anchorWorld,
		const ProceduralSpringSettings& a_settings) noexcept
	{
		if (!std::isfinite(a_deltaSeconds) || !IsFinite(a_anchorWorld)) {
			Reset();
			return {};
		}

		if (!_initialized) {
			_previousPosition = a_anchorWorld;
			_initialized = true;
			return _angles;
		}

		const SpringPoint displacement{
			a_anchorWorld.x - _previousPosition.x,
			a_anchorWorld.y - _previousPosition.y,
			a_anchorWorld.z - _previousPosition.z
		};
		const float resetDelta = std::max(
			a_settings.resetDeltaSeconds, kMinimumDeltaSeconds);
		const float teleportDistance = std::max(
			a_settings.teleportDistance, 0.01F);
		if (a_deltaSeconds <= kMinimumDeltaSeconds ||
		    a_deltaSeconds > resetDelta ||
		    Length(displacement) > teleportDistance) {
			Reset();
			_previousPosition = a_anchorWorld;
			_initialized = true;
			return {};
		}

		const SpringPoint velocity{
			displacement.x / a_deltaSeconds,
			displacement.y / a_deltaSeconds,
			displacement.z / a_deltaSeconds
		};
		const SpringPoint acceleration{
			(velocity.x - _previousVelocity.x) / a_deltaSeconds,
			(velocity.y - _previousVelocity.y) / a_deltaSeconds,
			(velocity.z - _previousVelocity.z) / a_deltaSeconds
		};
		_previousPosition = a_anchorWorld;
		_previousVelocity = velocity;

		const float maxAngle = std::max(
			a_settings.maxAngleDegrees, 0.0F) * kDegreesToRadians;
		const float response = std::max(a_settings.movementResponse, 0.0F);
		SpringAngles target{
			.xRadians = -acceleration.y * response,
			.yRadians = acceleration.x * response
		};
		ClampCone(target, maxAngle);

		const float smoothing = std::max(
			a_settings.accelerationSmoothing, 0.0F);
		const float blend = smoothing > 0.0F ?
			1.0F - std::exp(-smoothing * a_deltaSeconds) : 1.0F;
		_filteredTarget.xRadians +=
			(target.xRadians - _filteredTarget.xRadians) * blend;
		_filteredTarget.yRadians +=
			(target.yRadians - _filteredTarget.yRadians) * blend;
		ClampCone(_filteredTarget, maxAngle);

		if (maxAngle <= 0.0F) {
			_angles = {};
			_angularVelocity = {};
			return _angles;
		}

		const float stiffness = std::max(a_settings.stiffness, 0.0F);
		const float damping = std::max(a_settings.damping, 0.0F);
		const int steps = std::max(
			1, static_cast<int>(std::ceil(
				a_deltaSeconds / kMaximumIntegrationStep)));
		const float step = a_deltaSeconds / static_cast<float>(steps);
		for (int i = 0; i < steps; ++i) {
			_angularVelocity.xRadians +=
				(stiffness * (_filteredTarget.xRadians - _angles.xRadians) -
				 damping * _angularVelocity.xRadians) *
				step;
			_angularVelocity.yRadians +=
				(stiffness * (_filteredTarget.yRadians - _angles.yRadians) -
				 damping * _angularVelocity.yRadians) *
				step;
			_angles.xRadians += _angularVelocity.xRadians * step;
			_angles.yRadians += _angularVelocity.yRadians * step;
			ClampCone(_angles, maxAngle);
			RemoveOutwardVelocity(_angles, _angularVelocity, maxAngle);
		}
		return _angles;
	}

	SpringAngles ProceduralSpring::Angles() const noexcept
	{
		return _angles;
	}
}