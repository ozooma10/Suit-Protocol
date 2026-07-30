#pragma once

namespace SuitProtocol
{
	struct SpringPoint
	{
		float x{ 0.0F };
		float y{ 0.0F };
		float z{ 0.0F };
	};

	struct ProceduralSpringSettings
	{
		float stiffness{ 24.0F };
		float damping{ 6.5F };
		float movementResponse{ 0.035F };
		float accelerationSmoothing{ 12.0F };
		float maxAngleDegrees{ 22.0F };
		float teleportDistance{ 2.0F };
		float resetDeltaSeconds{ 0.25F };
	};

	struct SpringAngles
	{
		float xRadians{ 0.0F };
		float yRadians{ 0.0F };
	};

	class ProceduralSpring
	{
	public:
		void Reset() noexcept;

		[[nodiscard]] SpringAngles Update(
			float a_deltaSeconds,
			SpringPoint a_anchorWorld,
			const ProceduralSpringSettings& a_settings) noexcept;

		[[nodiscard]] SpringAngles Angles() const noexcept;

	private:
		SpringPoint _previousPosition;
		SpringPoint _previousVelocity;
		SpringAngles _filteredTarget;
		SpringAngles _angles;
		SpringAngles _angularVelocity;
		bool _initialized{ false };
	};
}