#include "Core/Protocol.h"

#include <cmath>
#include <limits>

namespace SuitProtocol
{
	Protocol::Protocol(IRuntime& a_runtime, ProtocolConfig a_config) :
		_runtime(a_runtime),
		_config(a_config)
	{}

	bool Protocol::AtLeast(Priority a_lhs, Priority a_rhs)
	{
		return static_cast<std::uint8_t>(a_lhs) >= static_cast<std::uint8_t>(a_rhs);
	}

	void Protocol::Queue(Request a_request)
	{
		if (a_request.serial == 0) {
			a_request.serial = _nextSerial++;
		}

		if (!_pending || AtLeast(a_request.priority, _pending->priority) ||
			a_request.target == _pending->target) {
			_pending = a_request;
			_desired = a_request.target;
		}
	}

	void Protocol::Submit(Request a_request)
	{
		if (a_request.priority == Priority::kVeryLow &&
			a_request.reason != RequestReason::kCosmetic) {
			a_request.priority = DefaultPriority(a_request.reason);
		}

		if (a_request.reason == RequestReason::kUnsafeEnvironment ||
			a_request.reason == RequestReason::kAnticipatedExposure) {
			_manualOverride.reset();
		} else if (a_request.reason == RequestReason::kManual) {
			_manualOverride = a_request.target;
		} else if (_manualOverride &&
			a_request.target != *_manualOverride &&
			a_request.priority != Priority::kCritical) {
			// Ambient policy must not immediately undo an explicit player choice.
			// Safety and ship-exit requests clear the override above.
			return;
		}

		if (_active) {
			if (a_request.target == _active->request.target) {
				if (AtLeast(a_request.priority, _active->request.priority)) {
					_active->request.priority = a_request.priority;
					_active->request.reason = a_request.reason;
				}
				_desired = a_request.target;
				if (a_request.target == TargetState::kSealed &&
					a_request.priority == Priority::kCritical) {
					_pending.reset();
					Abort(true);
				}
				return;
			}

			if (!AtLeast(a_request.priority, _active->request.priority)) {
				return;
			}

			Queue(a_request);
			if (a_request.target == TargetState::kSealed &&
				a_request.priority == Priority::kCritical) {
				Abort(false);
				_pending.reset();
				Finish(TargetState::kSealed);
				_desired = TargetState::kSealed;
			}
			return;
		}

		if (a_request.target == _stable) {
			_desired = a_request.target;
			_pending.reset();
			return;
		}

		Queue(a_request);
	}

	bool Protocol::CanStart(const Request& a_request, const Context& a_context)
	{
		if (a_context.loading) {
			return false;
		}

		if (a_request.target == TargetState::kSealed) {
			if (a_request.priority == Priority::kCritical) {
				return true;
			}
			return a_context.playerStable;
		}

		if (!a_context.playerStable) {
			return false;
		}

		if (!IsBreathable(_environment)) {
			// UNKNOWN is never breathable. Manual unsealing while exposed is the
			// one deliberate escape hatch when its advanced guard is disabled.
			return a_request.reason == RequestReason::kManual &&
			       IsExposed(_environment) && !_config.rejectUnsafeUnseal;
		}

		if (a_request.reason == RequestReason::kAutomaticSafeArea ||
			a_request.reason == RequestReason::kExternalPolicy) {
			return _safeSince >= 0.0 &&
			       (a_context.nowSeconds - _safeSince) >= _config.safeDwellSeconds;
		}
		return true;
	}

	void Protocol::Tick(const Context& a_context)
	{
		_lastTickAt = a_context.nowSeconds;
		SetEnvironment(a_context.environment);

		if (a_context.loading) {
			if (_active) {
				Interrupt(InterruptReason::kLoading, false);
			}
			_runtime.SetStowedHelmetVisible(false);
			_phase = Phase::kReconciling;
			return;
		}

		if (IsBreathable(_environment) && a_context.playerStable) {
			if (_safeSince < 0.0) {
				_safeSince = a_context.nowSeconds;
			}
		} else {
			_safeSince = -1.0;
		}

		if (_active || !_pending) {
			return;
		}

		Request request = *_pending;
		if (request.target == _stable) {
			_pending.reset();
			_desired = _stable;
			return;
		}

		if (request.target == TargetState::kUnsealed &&
			IsExposed(_environment) &&
			(request.reason != RequestReason::kManual ||
			 _config.rejectUnsafeUnseal)) {
			if (request.reason == RequestReason::kManual) {
				_runtime.Notify("EXTERNAL ENVIRONMENT UNSAFE");
			}
			_pending.reset();
			_desired = _stable;
			return;
		}

		if (request.target == TargetState::kUnsealed &&
			_environment == EnvironmentClass::kUnknown &&
			request.reason == RequestReason::kManual) {
			_runtime.Notify("ENVIRONMENT NOT CONFIRMED BREATHABLE");
			_pending.reset();
			_desired = _stable;
			_manualOverride.reset();
			return;
		}

		if (!CanStart(request, a_context)) {
			return;
		}

		const bool coolingDown =
			(a_context.nowSeconds - _lastFinishAt) < _config.transitionCooldownSeconds;
		if (coolingDown && request.priority != Priority::kCritical) {
			return;
		}

		_pending.reset();
		Start(request, a_context);
	}

	void Protocol::Start(const Request& a_request, const Context& a_context)
	{
		const bool urgentSeal =
			a_request.target == TargetState::kSealed &&
			(a_request.priority == Priority::kCritical || !a_context.playerStable);
		const bool instant =
			a_request.style == AnimationStyle::kInstant ||
			!a_context.animationAvailable ||
			urgentSeal;

		if (instant) {
			Finish(a_request.target);
			return;
		}

		Transition transition{
			.request = a_request,
			.snapshot = {
				.stable = _stable,
				.visualSealed = _runtime.VisualSealed()
			}
		};
		transition.sceneHandle =
			_runtime.StartTransition(a_request.target, a_request.style, a_request.serial);

		if (transition.sceneHandle == 0) {
			Finish(a_request.target);
			return;
		}

		_phase = a_request.target == TargetState::kSealed ?
			Phase::kSealing : Phase::kUnsealing;
		_active = transition;
	}

	void Protocol::Commit(Transition& a_transition)
	{
		if (a_transition.committed) {
			return;
		}
		a_transition.committed = true;
		_runtime.SetVisualSealed(IsSealed(a_transition.request.target));
	}

	void Protocol::OnCue(std::int32_t a_sceneHandle, std::string_view a_cue)
	{
		if (!_active || _active->sceneHandle != a_sceneHandle) {
			return;
		}

		if (a_cue == "suitprotocol.stow.suspend") {
			_runtime.SetStowedHelmetVisible(false);
		} else if (a_cue == "suitprotocol.stow.resume") {
			_runtime.SetStowedHelmetVisible(true);
		} else if (a_cue == "suitprotocol.helmet.show_head") {
			_runtime.SetVisualSealed(true);
		} else if (a_cue == "suitprotocol.helmet.hide_head") {
			_runtime.SetVisualSealed(false);
		} else if (a_cue == "suitprotocol.audio.seal") {
			_runtime.PlaySealFeedback();
		} else if (a_cue == "suitprotocol.audio.unseal") {
			_runtime.PlayUnsealFeedback();
		} else if (a_cue == "suitprotocol.transition.commit") {
			Commit(*_active);
		}
	}

	void Protocol::Finish(TargetState a_target)
	{
		_runtime.SetVisualSealed(IsSealed(a_target));
		_runtime.SetStowedHelmetVisible(a_target == TargetState::kUnsealed);
		_stable = a_target;
		_desired = _pending ? _pending->target : a_target;
		_phase = a_target == TargetState::kSealed ? Phase::kSealed : Phase::kUnsealed;
		_lastFinishAt = _lastTickAt;
	}

	void Protocol::Restore(const Snapshot& a_snapshot)
	{
		_runtime.SetVisualSealed(a_snapshot.visualSealed);
		_runtime.SetStowedHelmetVisible(a_snapshot.stable == TargetState::kUnsealed);
		_stable = a_snapshot.stable;
		_phase = IsSealed(_stable) ? Phase::kSealed : Phase::kUnsealed;
		_desired = _pending ? _pending->target : _stable;
		_lastFinishAt = _lastTickAt;
	}

	void Protocol::OnSceneEnd(std::int32_t a_sceneHandle, bool a_runtimeSucceeded)
	{
		if (!_active || _active->sceneHandle != a_sceneHandle) {
			return;
		}

		Transition finished = *_active;
		_active.reset();

		if (finished.committed) {
			Finish(finished.request.target);
		} else if (a_runtimeSucceeded &&
		           finished.request.target == TargetState::kSealed) {
			Finish(TargetState::kSealed);
		} else {
			Restore(finished.snapshot);
		}
	}

	void Protocol::Abort(bool a_forceDesired)
	{
		if (!_active) {
			return;
		}

		Transition interrupted = *_active;
		_active.reset();
		_runtime.StopTransition(interrupted.sceneHandle);

		const bool safetySeal =
			interrupted.request.target == TargetState::kSealed &&
			interrupted.request.priority == Priority::kCritical;
		if (interrupted.committed || a_forceDesired || safetySeal) {
			Finish(interrupted.request.target);
		} else {
			Restore(interrupted.snapshot);
		}
	}

	void Protocol::Interrupt(InterruptReason a_reason, bool a_forceDesired)
	{
		std::optional<Request> retry;
		if (_active && !_active->committed && !a_forceDesired) {
			switch (a_reason) {
			case InterruptReason::kMovement:
			case InterruptReason::kHit:
			case InterruptReason::kCombat:
			case InterruptReason::kWeaponDrawn:
			case InterruptReason::kExternalScene:
			case InterruptReason::kMenu:
			case InterruptReason::kDialogue:
			case InterruptReason::kFurniture:
				retry = _active->request;
				break;
			default:
				break;
			}
		}
		Abort(a_forceDesired);
		if (retry) {
			Queue(*retry);
		}
	}

	void Protocol::Reconcile(std::optional<TargetState> a_forcedState)
	{
		if (_active) {
			Abort(false);
		}

		_phase = Phase::kReconciling;
		_manualOverride.reset();

		const TargetState resolved = a_forcedState.value_or(
			_runtime.VisualSealed() ? TargetState::kSealed : TargetState::kUnsealed);
		_runtime.SetVisualSealed(IsSealed(resolved));
		_runtime.SetStowedHelmetVisible(resolved == TargetState::kUnsealed);
		_stable = resolved;
		_desired = resolved;
		_pending.reset();
		_phase = resolved == TargetState::kSealed ? Phase::kSealed : Phase::kUnsealed;
	}

	void Protocol::SetEnvironment(EnvironmentClass a_environment)
	{
		if (_environment == a_environment) {
			return;
		}

		_environment = a_environment;
		_safeSince = -1.0;

		if (IsExposed(_environment)) {
			_manualOverride.reset();
			if (_active && _active->request.target == TargetState::kUnsealed) {
				Abort(false);
			}
			return;
		}

		if (_environment != EnvironmentClass::kUnknown) {
			return;
		}

		// Transitional state retains the last stable presentation. A cosmetic
		// request from the previous cell must not survive into the next one.
		if (_pending && _pending->target == TargetState::kUnsealed) {
			if (_pending->reason == RequestReason::kManual) {
				_manualOverride.reset();
			}
			_pending.reset();
			_desired = _stable;
		}
		if (_active && _active->request.target == TargetState::kUnsealed) {
			if (_active->request.reason == RequestReason::kManual) {
				_manualOverride.reset();
			}
			Abort(false);
		}
	}

	void Protocol::ClearManualOverride()
	{
		_manualOverride.reset();
	}

	void Protocol::SetConfig(ProtocolConfig a_config)
	{
		_config = a_config;
	}

	Status Protocol::GetStatus() const
	{
		Status result{
			.phase = _phase,
			.stable = _stable,
			.desired = _desired,
			.pending = _pending,
			.manualOverride = _manualOverride
		};
		if (_active) {
			result.sceneHandle = _active->sceneHandle;
			result.committed = _active->committed;
			result.transitioning = true;
		}
		return result;
	}
}

