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
		float movementResponse{ 0.55F };
		float accelerationSmoothing{ 12.0F };
		float maxAngleDegrees{ 22.0F };
		float teleportDistance{ 2.0F };
		float resetDeltaSeconds{ 0.25F };

		bool operator==(const ProceduralSpringSettings&) const = default;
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
		SpringPoint _filteredVelocity;
		SpringAngles _angles;
		SpringAngles _angularVelocity;
		bool _initialized{ false };
		// _filteredVelocity is seeded from the FIRST measured velocity, not from
		// zero. Starting the filter at zero would read the anchor's whole
		// current speed as a velocity change on the frame after every reset and
		// inject a large false impulse (see Update).
		bool _velocityPrimed{ false };
	};
}