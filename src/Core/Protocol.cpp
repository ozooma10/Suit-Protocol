#include "Core/Protocol.h"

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
		// A same-target request is not automatically stronger. In particular,
		// ordinary policy must never downgrade a critical pending safety seal.
		if (!_pending || AtLeast(a_request.priority, _pending->priority)) {
			// The deferral clock belongs to the target, not to one submission:
			// a vanilla decision reasserted every frame must still time out.
			if (!_pending || _pending->target != a_request.target) {
				_pendingSince = -1.0;
			}
			_pending = a_request;
			_desired = a_request.target;
		}
	}

	bool Protocol::ToggleHelmetHold()
	{
		if (_helmetHoldSceneHandle != 0) {
			EndHelmetHold(true);
			return true;
		}

		if (_active || _pending ||
			_stable != TargetState::kUnsealed ||
			_desired != TargetState::kUnsealed ||
			_runtime.VisualSealed()) {
			_runtime.Notify("UNSEAL HELMET FIRST");
			return false;
		}

		_deferredSceneEvents.clear();
		_helmetHoldEntered = false;
		_sceneStartInProgress = true;
		const auto handle = _runtime.StartHelmetHold();
		_sceneStartInProgress = false;
		if (handle == 0) {
			_deferredSceneEvents.clear();
			_runtime.Notify("HELMET HOLD UNAVAILABLE");
			return false;
		}

		_helmetHoldSceneHandle = handle;
		ReplayDeferredSceneEvents(handle);
		return true;
	}

	void Protocol::Submit(Request a_request)
	{
		if (a_request.priority == Priority::kVeryLow &&
			a_request.reason != RequestReason::kCosmetic) {
			a_request.priority = DefaultPriority(a_request.reason);
		}

		if (a_request.reason == RequestReason::kManual &&
			a_request.target == TargetState::kUnsealed &&
			IsExposed(_environment) && _config.rejectUnsafeUnseal) {
			_runtime.Notify("EXTERNAL ENVIRONMENT UNSAFE");
			return;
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

		if (a_request.target == TargetState::kSealed &&
			_helmetHoldSceneHandle != 0) {
			a_request.fromHelmetHold = _helmetHoldEntered;
			EndHelmetHold(!a_request.fromHelmetHold);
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

			// A second manual press is a countermand, not a request to patiently
			// finish the wrong animation and then play another one. Before the
			// cue-gated commit this restores the starting snapshot. After commit
			// it finalizes the visible result and queues the inverse for the same
			// protocol tick; manual requests bypass the ordinary cooldown below.
			if (a_request.reason == RequestReason::kManual) {
				const bool fromHelmetHold =
					a_request.target == TargetState::kSealed && _active->holdingHelmet;
				a_request.fromHelmetHold = fromHelmetHold;
				_pending.reset();
				Abort(false, fromHelmetHold);
				if (a_request.target == _stable) {
					_desired = _stable;
				} else {
					Queue(a_request);
				}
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

		if (a_context.deferral != DeferralReason::kNone &&
			NeedsCleanWindow(a_request, a_context)) {
			return false;
		}

		if (a_request.target == TargetState::kSealed) {
			if (a_request.priority == Priority::kCritical ||
				a_request.reason == RequestReason::kCombat) {
				return true;
			}
			return a_context.playerStable;
		}

		if (!a_context.playerStable) {
			return false;
		}

		if (!IsBreathable(_environment)) {
			// Automatic policy always waits for a confirmed-safe reading.
			if (a_request.reason != RequestReason::kManual) {
				return false;
			}
			// UNKNOWN was never *reported* unsafe, so an explicit player request
			// wins there. EXPOSED honors the advanced guard.
			return !IsExposed(_environment) || !_config.rejectUnsafeUnseal;
		}

		if (a_request.reason == RequestReason::kAutomaticSafeArea ||
			a_request.reason == RequestReason::kExternalPolicy) {
			return _safeSince >= 0.0 &&
			       (a_context.nowSeconds - _safeSince) >= _config.safeDwellSeconds &&
			       !a_context.automaticUnsealHeld;
		}
		return true;
	}

	bool Protocol::NeedsCleanWindow(
		const Request& a_request, const Context& a_context) const
	{
		// Only automatic motion waits for a clean window. An instant swap, or a
		// request that will resolve instantly anyway, has nothing to look bad.
		return IsAutomaticRequest(a_request) &&
		       a_context.animationAvailable &&
		       ResolveStyle(a_request, a_context) != AnimationStyle::kInstant;
	}

	bool Protocol::AutomaticFallbackDue(
		const Request& a_request, const Context& a_context) const
	{
		if (!IsAutomaticRequest(a_request)) {
			return false;
		}
		// The fallback performs vanilla's swap; it never unseals somewhere the
		// classifier has not confirmed breathable.
		if (a_request.target == TargetState::kUnsealed &&
			!IsBreathable(_environment)) {
			return false;
		}
		return IsPermanentDeferral(a_context.deferral) ||
		       (_pendingSince >= 0.0 &&
		        (a_context.nowSeconds - _pendingSince) >=
		            _config.deferralTimeoutSeconds);
	}

	void Protocol::FallBackToInstant(TargetState a_target)
	{
		// Silent by design: the player sees exactly the vanilla instant swap.
		++_automaticFallbacks;
		Finish(a_target);
	}

	AnimationStyle Protocol::ResolveStyle(
		const Request& a_request, const Context& a_context) const
	{
		if (a_request.style == AnimationStyle::kInstant) {
			return AnimationStyle::kInstant;
		}
		if (a_request.style != AnimationStyle::kAdaptive) {
			// kQuick is a legacy/API alias. There is only one animated playback
			// path, using the scene's authored timing at normal speed.
			return AnimationStyle::kFull;
		}

		if (a_request.target == TargetState::kSealed &&
			(a_request.priority == Priority::kCritical ||
			 (a_request.reason == RequestReason::kCombat && a_context.inCombat))) {
			return AnimationStyle::kInstant;
		}

		return AnimationStyle::kFull;
	}

	void Protocol::Tick(const Context& a_context)
	{
		_lastTickAt = a_context.nowSeconds;
		SetEnvironment(a_context.environment);

		if (a_context.loading) {
			_runtime.SetHairSuppressed(false);
			_runtime.SetHairFade(1.0F, 0.0F);
			_runtime.SetHairCompression(0.0F, 0.0F);
			EndHelmetHold(false);
			_manualOverride.reset();
			_pending.reset();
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
				_manualOverride.reset();
			}
			_pending.reset();
			_desired = _stable;
			return;
		}

		if (IsAutomaticRequest(request) &&
			a_context.deferral == DeferralReason::kLoading) {
			// A door fade can keep the old cell/policy alive beyond the timeout.
			// Keep the committed presentation until the destination is usable;
			// neither motion nor an instant fallback may consume that old policy.
			_pendingSince = -1.0;
			_safeSince = -1.0;
			return;
		}

		if (_pendingSince < 0.0) {
			_pendingSince = a_context.nowSeconds;
		}
		if (!CanStart(request, a_context)) {
			if (AutomaticFallbackDue(request, a_context)) {
				_pending.reset();
				FallBackToInstant(request.target);
			}
			return;
		}

		const bool coolingDown =
			(a_context.nowSeconds - _lastFinishAt) < _config.transitionCooldownSeconds;
		const bool responsiveRequest =
			request.reason == RequestReason::kManual ||
			request.reason == RequestReason::kAnticipatedExposure ||
			request.reason == RequestReason::kCombat;
		if (coolingDown && request.priority != Priority::kCritical &&
			!responsiveRequest) {
			return;
		}

		_pending.reset();
		Start(request, a_context);
	}

	void Protocol::Start(const Request& a_request, const Context& a_context)
	{
		Request resolvedRequest = a_request;
		resolvedRequest.style = ResolveStyle(a_request, a_context);
		const bool urgentSeal =
			a_request.target == TargetState::kSealed &&
			(a_request.priority == Priority::kCritical ||
			 !a_context.playerStable);
		const bool instant =
			resolvedRequest.style == AnimationStyle::kInstant ||
			!a_context.animationAvailable ||
			urgentSeal;

		// A missing runtime must not hide the real helmet without a handoff.
		// Explicit instant mode is deliberate; sealing still has a safe fallback.
		if (!a_context.animationAvailable && a_request.target == TargetState::kUnsealed &&
			resolvedRequest.style != AnimationStyle::kInstant) {
			if (IsAutomaticRequest(a_request)) {
				// Automatic motion that cannot animate is vanilla's instant swap.
				FallBackToInstant(a_request.target);
				return;
			}
			_desired = _stable;
			_manualOverride.reset();
			_runtime.Notify("HELMET ANIMATION UNAVAILABLE");
			return;
		}

		if (instant) {
			Finish(a_request.target);
			return;
		}

		Transition transition{
			.request = resolvedRequest,
			.snapshot = {
				.stable = _stable,
				.visualSealed = _runtime.VisualSealed()
			}
		};
		_deferredSceneEvents.clear();
		_sceneStartInProgress = true;
		transition.sceneHandle = _runtime.StartTransition(resolvedRequest);
		_sceneStartInProgress = false;

		if (transition.sceneHandle == 0) {
			_deferredSceneEvents.clear();
			if (a_request.target == TargetState::kSealed) {
				Finish(TargetState::kSealed);
			} else if (IsAutomaticRequest(a_request)) {
				// Nothing was hidden before the start failed; perform vanilla's
				// decision as its instant swap instead of disagreeing with it.
				FallBackToInstant(TargetState::kUnsealed);
			} else {
				Restore(transition.snapshot);
				_manualOverride.reset();
				_runtime.Notify("HELMET ANIMATION FAILED");
			}
			return;
		}

		_phase = a_request.target == TargetState::kSealed ?
			Phase::kSealing : Phase::kUnsealing;
		_active = std::move(transition);
		ReplayDeferredSceneEvents(_active->sceneHandle);
	}

	void Protocol::ReplayDeferredSceneEvents(std::int32_t a_sceneHandle)
	{
		auto events = std::move(_deferredSceneEvents);
		_deferredSceneEvents.clear();
		for (const auto& event : events) {
			if (event.sceneHandle != a_sceneHandle) {
				continue;
			}
			if (event.sceneEnd) {
				OnSceneEnd(event.sceneHandle, event.runtimeSucceeded);
			} else {
				OnCue(event.sceneHandle, event.cue);
			}
		}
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
		if (_sceneStartInProgress) {
			// OSF can synchronously emit lifecycle cues before StartScene
			// returns its handle. Copy the borrowed cue and bind it only after
			// the returned handle identifies this transition.
			_deferredSceneEvents.push_back(DeferredSceneEvent{
				.sceneHandle = a_sceneHandle,
				.cue = std::string(a_cue)
			});
			return;
		}

		if (_helmetHoldSceneHandle == a_sceneHandle) {
			if (a_cue == "suitprotocol.stow.suspend") {
				_runtime.SetStowedHelmetVisible(false);
			} else if (a_cue == "suitprotocol.hold.enter") {
				_helmetHoldEntered = true;
				_runtime.SetStowedHelmetVisible(false);
			} else if (a_cue == "suitprotocol.hold.exit") {
				_helmetHoldEntered = false;
			} else if (a_cue == "suitprotocol.stow.handoff") {
				_helmetHoldEntered = false;
				_runtime.BeginStowedHelmetHandoff();
			} else if (a_cue == "suitprotocol.hold.stow.resume" ||
				a_cue == "suitprotocol.stow.resume") {
				// Compatibility for older finite-hold exports.
				_helmetHoldEntered = false;
				_runtime.SetStowedHelmetVisible(true);
			}
			return;
		}
		if (!_active || _active->sceneHandle != a_sceneHandle) {
			return;
		}

		if (a_cue == "suitprotocol.hair.fade_out") {
			_runtime.SetHairFade(0.0F, kHairFadeOutSeconds);
		} else if (a_cue == "suitprotocol.hair.fade_hidden") {
			// Hair is under the worn helmet: hide it before the helmet is removed.
			_runtime.SetHairFade(0.0F, 0.0F);
		} else if (a_cue == "suitprotocol.hair.fade_in") {
			_runtime.SetHairFade(1.0F, kHairFadeInSeconds);
		} else if (a_cue == "suitprotocol.hair.compress_approach") {
			// Equip: begin pressing as the shell approaches the hair.
			_runtime.SetHairCompression(kHairCompressPartial, kHairCompressPartialSeconds);
		} else if (a_cue == "suitprotocol.hair.compress") {
			// Equip: fully pressed by contact.
			_runtime.SetHairCompression(1.0F, kHairCompressSeconds);
		} else if (a_cue == "suitprotocol.hair.compress_hidden") {
			// Removal: compress under the worn helmet so hair reappears pressed.
			_runtime.SetHairCompression(1.0F, 0.0F);
		} else if (a_cue == "suitprotocol.hair.relax_partial") {
			// Removal: ease most of the press off as the shell clears the hair.
			_runtime.SetHairCompression(kHairCompressPartial, kHairCompressPartialSeconds);
		} else if (a_cue == "suitprotocol.hair.relax") {
			_runtime.SetHairCompression(0.0F, kHairRelaxSeconds);
		} else if (a_cue == "suitprotocol.hair.hide") {
			_runtime.SetHairSuppressed(true);
		} else if (a_cue == "suitprotocol.hair.release") {
			_runtime.SetHairSuppressed(false);
		} else if (a_cue == "suitprotocol.hold.enter") {
			_active->holdingHelmet = true;
			_runtime.SetStowedHelmetVisible(false);
		} else if (a_cue == "suitprotocol.hold.exit") {
			_active->holdingHelmet = false;
		} else if (a_cue == "suitprotocol.stow.suspend") {
			_runtime.SetStowedHelmetVisible(false);
		} else if (a_cue == "suitprotocol.stow.resume") {
			_runtime.SetStowedHelmetVisible(true);
		} else if (a_cue == "suitprotocol.stow.handoff") {
			_active->holdingHelmet = false;
			_runtime.BeginStowedHelmetHandoff();
		} else if (a_cue == "suitprotocol.helmet.show_head") {
			// Reveal while the scalp/hood guard is still active. The runtime
			// transfers its current visibility to the native helmet rather than
			// briefly restoring the old helmet-off hair. Release is idempotent.
			_runtime.SetVisualSealed(true);
			_runtime.SetHairSuppressed(false);
		} else if (a_cue == "suitprotocol.helmet.hide_head") {
			_runtime.SetVisualSealed(false);
		} else if (a_cue == "suitprotocol.transition.commit") {
			Commit(*_active);
		}
	}

	void Protocol::Finish(TargetState a_target, bool a_restoreStow)
	{
		_runtime.SetHairSuppressed(false);
		_runtime.SetHairFade(1.0F, kHairFadeInSeconds);
		_runtime.SetHairCompression(0.0F, kHairRelaxSeconds);
		_runtime.SetVisualSealed(IsSealed(a_target));
		_runtime.SetStowedHelmetVisible(
			a_restoreStow && a_target == TargetState::kUnsealed);
		_stable = a_target;
		_desired = _pending ? _pending->target : a_target;
		_phase = a_target == TargetState::kSealed ? Phase::kSealed : Phase::kUnsealed;
		_lastFinishAt = _lastTickAt;
	}

	void Protocol::Restore(const Snapshot& a_snapshot)
	{
		_runtime.SetHairSuppressed(false);
		_runtime.SetHairFade(1.0F, kHairFadeInSeconds);
		_runtime.SetHairCompression(0.0F, kHairRelaxSeconds);
		_runtime.SetVisualSealed(a_snapshot.visualSealed);
		_runtime.SetStowedHelmetVisible(a_snapshot.stable == TargetState::kUnsealed);
		_stable = a_snapshot.stable;
		_phase = IsSealed(_stable) ? Phase::kSealed : Phase::kUnsealed;
		_desired = _pending ? _pending->target : _stable;
		_lastFinishAt = _lastTickAt;
	}

	void Protocol::OnSceneEnd(std::int32_t a_sceneHandle, bool a_runtimeSucceeded)
	{
		if (_sceneStartInProgress) {
			_deferredSceneEvents.push_back(DeferredSceneEvent{
				.sceneHandle = a_sceneHandle,
				.sceneEnd = true,
				.runtimeSucceeded = a_runtimeSucceeded
			});
			return;
		}

		if (_helmetHoldSceneHandle == a_sceneHandle) {
			_helmetHoldSceneHandle = 0;
			_helmetHoldEntered = false;
			if (_stable == TargetState::kUnsealed &&
				_desired == TargetState::kUnsealed) {
				_runtime.SetStowedHelmetVisible(true);
			}
			return;
		}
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
		} else if (IsAutomaticRequest(finished.request) &&
		           (finished.request.target == TargetState::kSealed ||
		            IsBreathable(_environment))) {
			// A failed automatic scene never leaves a half state: Finish writes
			// the complete vanilla result, as the instant swap would have.
			FallBackToInstant(finished.request.target);
		} else {
			Restore(finished.snapshot);
		}
	}

	void Protocol::Abort(bool a_forceDesired, bool a_preserveHelmetHandoff)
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
			Finish(interrupted.request.target, !a_preserveHelmetHandoff);
		} else {
			Restore(interrupted.snapshot);
		}
	}

	void Protocol::EndHelmetHold(bool a_restoreStow)
	{
		if (_helmetHoldSceneHandle == 0) {
			return;
		}

		const auto handle = _helmetHoldSceneHandle;
		_helmetHoldSceneHandle = 0;
		_helmetHoldEntered = false;
		if (a_restoreStow && _stable == TargetState::kUnsealed) {
			_runtime.SetStowedHelmetVisible(true);
		}
		_runtime.StopTransition(handle);
	}

	void Protocol::Interrupt(InterruptReason a_reason, bool a_forceDesired)
	{
		_runtime.SetHairSuppressed(false);
		_runtime.SetHairFade(1.0F, kHairFadeInSeconds);
		_runtime.SetHairCompression(0.0F, kHairRelaxSeconds);
		EndHelmetHold(true);
		std::optional<Request> retry;
		if (_active && !_active->committed && !_active->holdingHelmet &&
			!a_forceDesired) {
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
			retry->fromHelmetHold = false;
			Queue(*retry);
		}
	}

	void Protocol::ResetForLoad()
	{
		_active.reset();
		_pending.reset();
		_manualOverride.reset();
		_helmetHoldSceneHandle = 0;
		_helmetHoldEntered = false;
		_deferredSceneEvents.clear();
		_sceneStartInProgress = false;
		_environment = EnvironmentClass::kUnknown;
		_safeSince = -1.0;
		_pendingSince = -1.0;
		_lastFinishAt = -std::numeric_limits<double>::infinity();
		_phase = Phase::kReconciling;
	}

	void Protocol::Reconcile(std::optional<TargetState> a_forcedState)
	{
		_runtime.SetHairSuppressed(false);
		_runtime.SetHairFade(1.0F, kHairFadeInSeconds);
		_runtime.SetHairCompression(0.0F, kHairRelaxSeconds);
		EndHelmetHold(false);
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
			EndHelmetHold(true);
			_manualOverride.reset();
			if (_active && _active->request.target == TargetState::kUnsealed) {
				Abort(false);
			}
			return;
		}

		if (_environment != EnvironmentClass::kUnknown) {
			return;
		}
		EndHelmetHold(true);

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
			.helmetHoldSceneHandle = _helmetHoldSceneHandle,
			.holdingHelmet = _helmetHoldEntered,
			.pending = _pending,
			.manualOverride = _manualOverride,
			.automaticFallbacks = _automaticFallbacks
		};
		if (_active) {
			result.active = _active->request;
			result.sceneHandle = _active->sceneHandle;
			result.committed = _active->committed;
			result.holdingHelmet = _active->holdingHelmet;
		}
		return result;
	}
}

