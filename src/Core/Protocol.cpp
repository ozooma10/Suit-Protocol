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

		if (_config.rejectUnsafeUnseal && a_context.environmentUnsafe) {
			return false;
		}
		if (!a_context.playerStable) {
			return false;
		}
		if (a_request.reason == RequestReason::kAutomaticSafeArea) {
			return _safeSince >= 0.0 &&
			       (a_context.nowSeconds - _safeSince) >= _config.safeDwellSeconds;
		}
		return true;
	}

	void Protocol::Tick(const Context& a_context)
	{
		_lastTickAt = a_context.nowSeconds;
		_unsafe = a_context.environmentUnsafe;

		if (a_context.loading) {
			if (_active) {
				Interrupt(InterruptReason::kLoading, true);
			}
			_runtime.SetStowedHelmetVisible(false);
			_phase = Phase::kReconciling;
			return;
		}

		if (!_unsafe && a_context.playerStable) {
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

		if (_config.rejectUnsafeUnseal &&
			request.target == TargetState::kUnsealed &&
			a_context.environmentUnsafe) {
			if (request.reason == RequestReason::kManual) {
				_runtime.Notify("EXTERNAL ENVIRONMENT UNSAFE");
				_pending.reset();
				_desired = _stable;
			}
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

		Transition transition;
		transition.request = a_request;
		transition.snapshot.stable = _stable;
		transition.snapshot.visualSealed = _runtime.VisualSealed();
		transition.snapshot.flashlightEnabled = _runtime.FlashlightEnabled();
		transition.snapshot.helmetForm = _runtime.EquippedHelmetForm();
		transition.sceneHandle =
			_runtime.StartTransition(a_request.target, a_request.style, a_request.serial);

		if (transition.sceneHandle == 0) {
			// Sealing must be decisive. Unsealing may also resolve immediately here because
			// CanStart has already proven the environment and actor state are safe.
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

	void Protocol::CleanupTransition(const Transition& a_transition)
	{
		_runtime.RestoreFlashlight(a_transition.snapshot.flashlightEnabled);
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

	void Protocol::OnSceneEnd(std::int32_t a_sceneHandle, bool a_runtimeSucceeded)
	{
		if (!_active || _active->sceneHandle != a_sceneHandle) {
			return;
		}

		Transition finished = *_active;
		_active.reset();
		CleanupTransition(finished);

		if (finished.committed) {
			Finish(finished.request.target);
		} else if (a_runtimeSucceeded &&
		           finished.request.target == TargetState::kSealed) {
			// A missing/late commit cue must never leave an exposure request unsealed.
			Finish(TargetState::kSealed);
		} else {
			_runtime.SetVisualSealed(finished.snapshot.visualSealed);
			_runtime.SetStowedHelmetVisible(
				finished.snapshot.stable == TargetState::kUnsealed);
			_stable = finished.snapshot.stable;
			_phase = _stable == TargetState::kSealed ? Phase::kSealed : Phase::kUnsealed;
			_desired = _pending ? _pending->target : _stable;
			_lastFinishAt = _lastTickAt;
		}
	}

	void Protocol::Abort(bool a_forceDesired)
	{
		if (!_active) {
			return;
		}

		Transition interrupted = *_active;
		_active.reset();  // Scene-end callback caused by Stop is now stale by construction.
		_runtime.StopTransition(interrupted.sceneHandle);
		CleanupTransition(interrupted);

		const bool safetySeal =
			interrupted.request.target == TargetState::kSealed &&
			interrupted.request.priority == Priority::kCritical;
		if (interrupted.committed || a_forceDesired || safetySeal) {
			Finish(interrupted.request.target);
		} else {
			_runtime.SetVisualSealed(interrupted.snapshot.visualSealed);
			_runtime.SetStowedHelmetVisible(
				interrupted.snapshot.stable == TargetState::kUnsealed);
			_stable = interrupted.snapshot.stable;
			_phase = _stable == TargetState::kSealed ? Phase::kSealed : Phase::kUnsealed;
			_desired = _pending ? _pending->target : _stable;
			_lastFinishAt = _lastTickAt;
		}
	}

	void Protocol::Interrupt(InterruptReason, bool a_forceDesired)
	{
		Abort(a_forceDesired);
	}

	void Protocol::Reconcile(std::optional<TargetState> a_forcedState)
	{
		if (_active) {
			Abort(false);
		}

		_phase = Phase::kReconciling;

		const TargetState resolved = a_forcedState.value_or(
			_runtime.VisualSealed() ? TargetState::kSealed : TargetState::kUnsealed);
		_runtime.SetVisualSealed(IsSealed(resolved));
		_runtime.SetStowedHelmetVisible(resolved == TargetState::kUnsealed);
		_stable = resolved;
		_desired = resolved;
		_pending.reset();
		_phase = resolved == TargetState::kSealed ? Phase::kSealed : Phase::kUnsealed;
	}

	// Live tuning only. Transaction state (_safeSince, _lastFinishAt, _pending,
	// _active) is deliberately left alone: this runs under the caller's lock and
	// may land mid-transition, where resetting it would be a correctness bug.
	void Protocol::SetConfig(ProtocolConfig a_config)
	{
		_config = a_config;
	}

	Status Protocol::GetStatus() const
	{
		Status result;
		result.phase = _phase;
		result.stable = _stable;
		result.desired = _desired;
		result.pending = _pending;
		if (_active) {
			result.sceneHandle = _active->sceneHandle;
			result.committed = _active->committed;
			result.transitioning = true;
		}
		return result;
	}
}

