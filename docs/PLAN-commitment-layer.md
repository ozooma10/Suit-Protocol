# Commitment layer

Design for the intent/commitment layer in `Protocol`. Written 2026-10-21 against
commit `8619319`. This is the first of two phases: this phase makes a reversal
graceful, the next phase stops the departure trigger from firing on a glance.
Nothing here changes which state vanilla ends up in, so pillar 2 is preserved by
construction.

## What `Protocol` is missing

`Protocol` models a target state with priorities. A `Request` is instantaneous
and stateless: it is evaluated against the current phase, started, and forgotten.
There is no representation of how long a reached state should be trusted.

The consequence is that reversing a decision costs the same as making one.
Vanilla's instant swap can afford that, because reversing a swap is free. An
animated beat cannot: it has a duration, it commits the hands, and undoing it
immediately reads as indecision rather than as motion.

The observable form is the door-glance loop. A reticle dwell seals the helmet
(hip to hand to head), the aim is lost, `CancelAnticipatedExposure` withdraws the
intent, and the indoor policy animates the whole thing back off within
`transitionCooldownSeconds` (0.25 s). One glance costs two full beats and ends
where it started.

## Scope, after reading the code

The audit proposed four sub-mechanisms. Two do not survive contact with the
implementation, and are dropped rather than built:

- **Scheduled starts** (pick a natural moment instead of firing the frame the
  gate opens) would duplicate delays that already exist, though not uniformly.
  `Protocol.cpp:224` resets `m_safeSince` on `!playerStable` only, which covers
  the blocker-derived deferrals that `TransitionBlocker` reports; a removal
  after a menu, dialogue or furniture blocker does wait out `safeDwellSeconds`
  again. The separately supplied deferrals — `Sprinting`, `Airborne`,
  `Swimming`, `ScriptedScene`, `Combat` — leave the dwell clock running, so a
  removal can start on the frame the deferral clears. Most of those carry their
  own trailing delay, though: `sprintLatchSeconds` is 0.5 and
  `airborneLatchSeconds` 0.75, measured from the last fast sample, so "the frame
  the gate opens" is already half a second after the player stopped, and
  `Combat` is additionally held by `combatUnsealHoldSeconds` (4.0) through both
  the deferral and `CanStart`'s `automaticUnsealHeld` test. That leaves
  `Swimming` and `ScriptedScene`, from `ReadBodyDeferral`, as the only paths
  that really do release into an already-satisfied dwell. A scheduled start
  would stack on top of a latch everywhere else.
  Sealing has no dwell at all, but a seal firing promptly when vanilla says to
  seal is the wanted behavior.

  If in-game testing shows a post-swim or post-scene removal snapping, the fix
  is to reset `m_safeSince` on any non-`None` deferral rather than only on
  `!playerStable` — a one-line change to the same statement, not a new
  mechanism. That is the cheaper experiment and should be tried first.
- **Splitting `playerStable`** is lower value than the audit implied. The
  `urgentSeal` term at `Protocol.cpp:312` is reachable mainly for a `Combat`-reason
  seal, where `ResolveStyle` already chooses `Instant` while `inCombat`. For
  ordinary requests a blocker becomes a `DeferralReason` upstream and `CanStart`
  refuses before `urgentSeal` is consulted. Noted as a cleanup, not a pillar of
  this design.

What remains is one mechanism and two corrections. One mechanism is the right
size: the stiffness has a single cause, and a layer with four knobs would be
harder to reason about than the behavior it replaces.

## Commitment

**A state reached by animated motion is committed for a bounded window. While it
is committed, an automatic request for the opposite state is held, not started.**

Held, not dropped. Vanilla remains authoritative about the final worn state, so
discarding its decision would let the mod diverge permanently. Holding keeps the
request pending with its clock paused: the mod stays in the committed state for
the window, then performs the decision as motion. A genuine environment change
still lands, one beat later. If the intent is renewed during the window, the
pending request is superseded and nothing ever plays.

Only animated motion earns commitment. A state reached through
`FallBackToInstant` earns none, because reversing a swap that the player saw as
a swap costs nothing. This keeps the semantics narrow: the window exists to
protect an animation from looking indecisive, not to second-guess vanilla.

### One window, not two

An earlier draft gave an honored departure seal a long window and a withdrawn
one a short window. That distinction is both unreachable and unnecessary, and
dropping it removes a configuration field and a provenance problem.

**Unreachable.** `CancelAnticipatedExposure` only marks `m_active`. Once
`OnSceneEnd` has cleared the transition there is nothing left to mark, so a look
away *after* the seal lands — the ordinary case — could not select the short
window. Preserving the finished request's provenance just to shorten it later
would mean carrying a second copy of the departure reason past the end of its
scene.

**Unnecessary.** While a departure intent is live, `RuntimeService.cpp:288`
skips `ObserveVanillaPresentation` entirely, so no removal is ever submitted and
there is nothing for a window to hold back. `DepartureIntent::Active` stays true
through `m_activatedUntil`, which covers the 30 s after the exit is activated.
And once the player actually travels, the environment class changes and any
window is cleared. The long window therefore only ever applied to the gap
between releasing the intent and walking through the door — which is precisely
the glance case the short window was for.

So every animated automatic beat earns the same window:

| Reached by | Window |
|---|---|
| Any automatic beat that reached its `transition.commit` cue | `commitmentSeconds` |
| `Manual` | `commitmentSeconds`, on top of the existing `m_manualOverride` |
| `UnsafeEnvironment` (critical) | none; it is instant and the environment holds it |
| `FallBackToInstant`, or a forced finish with no commit cue | none |

The sequence after an abandoned glance is then seal, pause, unseal: two beats,
separated, reading as putting the helmet on and changing your mind rather than
as a twitch.

### State and call sites

```cpp
// Protocol private state
TargetState m_committedState{ TargetState::Sealed };
double      m_committedUntil{ -std::numeric_limits<double>::infinity() };
```

Set from the animated completion paths only, using `m_lastTickAt` as the clock
(the same source `Settle` already uses for `m_lastFinishAt`). The condition at
both sites is exactly `committed`, meaning the scene reached its
`transition.commit` cue:

- `OnSceneEnd`, when `finished.committed` — **not** on the whole
  `finished.committed || (runtimeSucceeded && IsSealed(target))` branch. The
  second disjunct finishes a seal whose scene ended without ever emitting the
  commit cue, which is a bookkeeping completion, not a visible one.
- `Abort`, when `interrupted.committed` — **not** on the whole
  `interrupted.committed || forceDesired || safetySeal` branch at
  `Protocol.cpp:449`. `forceDesired` is reachable from `Abort(true)` at
  `Protocol.cpp:111`, which force-finishes a transition that may never have
  reached its cue; rewarding it would contradict the rule above and could hand a
  snapped-sealed departure a full window. `safetySeal` is `Critical` and earns
  nothing by the table anyway.
- Not in `FallBackToInstant`, and not in `Restore` (nothing moved).

Using the commit cue as the sole test is what makes "only animated motion earns
commitment" enforceable rather than aspirational: the cue *is* the signal that
the helmet visibly changed hands.

Threading a parameter through `Settle`/`Finish` was considered and rejected:
`Finish` is called from six places with different meanings, and a defaulted flag
on all of them is easy to get wrong. Recording the commitment at the two
animated sites keeps the rule where `committed` is still in scope.

Checked in `Tick`, immediately before `CanStart`:

```cpp
if (CommitmentHolds(request, context)) {
    m_pendingSince = -1.0;   // a hold is not time spent waiting on a blocker
    return;
}
```

```cpp
bool Protocol::CommitmentHolds(const Request& request, const Context& context) const
{
    return m_config.commitmentSeconds > 0.0 && IsAutomaticRequest(request) &&
        request.target != m_committedState && context.nowSeconds < m_committedUntil;
}
```

Resetting `m_pendingSince` is the load-bearing line. Without it the 5 s
`deferralTimeoutSeconds` expires during the hold and `AutomaticFallbackDue`
snaps the helmet instantly — the exact outcome this design removes. The existing
`DeferralReason::Loading` and `automaticTransitionAfter` branches already pause
the clock the same way, so the pattern is established.

### What clears a commitment

A commitment means "no new information has arrived." Any of these is new
information and drops it immediately:

- `SetEnvironment` to a different class, inside the existing changed-branch
  early-out. This is what makes a real door transit work: travelling to vacuum
  changes the class, so the destination's policy is free to seal at once.
  `Unknown` counts as a different class, so the transient `Unknown` that follows
  an evidence reset also clears the window.
- A `Manual` submission, and any `Priority::Critical` request.
- `ResetForLoad` and `Reconcile`.

An earlier draft also promised that a cell change which does not change the
environment class would preserve the window. **That promise is withdrawn**: it
is not deliverable from inside `Protocol`, because two integration paths clear
it regardless.

- `CompanionSession::Tick` reconciles on every cell change
  (`CompanionSession.cpp:59`), so a companion loses its window at every cell
  boundary. This is acceptable as behavior — a companion crossing a boundary is
  travelling, and `Reconcile` also clears `m_pending`, so no reversal beat can
  fire out of it — but it is not the stated guarantee.
- On the player side, evidence resets can leave the classification at `Unknown`
  until the next observer edge, which by the rule above clears the window.
  Reconciliation already clears it explicitly, so the two agree, but the window
  is less durable than "same class, same window" implies.

Preserving a window across same-class cell changes would need changes in
`CompanionSession` and in how evidence resets are reported, both outside this
phase. What this design guarantees is narrower and checkable: a window survives
continued movement and policy re-assertion within one classification, and
nothing more.

## Cancel versus reverse

Three outcomes are possible when a departure intent is withdrawn; only one is
implemented today.

1. **Before the `transition.commit` cue.** The helmet has not visually reached
   the head. Commit `9e0a053` chose to let the scene finish rather than snap the
   prop back to the hip, and `TestCancelDepartureFinishesMotionBeforeIndoorRemoval`
   encodes that. Keep it — but it must earn commitment, or a withdrawn seal is
   undone the moment it lands, which is the present bug.
2. **Committed, scene still playing.** Finishing is correct and unchanged.
3. **Scene complete.** Not handled today; commitment covers it.

So `CancelAnticipatedExposure` keeps its current body unchanged, and
`Transition::departureWithdrawn` gains no new reader. With a single window there
is nothing for a withdrawal to select: a departure seal that reached its commit
cue earns the same `commitmentSeconds` whether the intent was withdrawn before
the scene ended or not. Case 1 therefore needs no extra bookkeeping, which is
what makes keeping commit `9e0a053`'s behavior free.

## Removing the manufactured decision edge

`UpdateDeparture` calls `m_vanilla.Forget()` when anticipation releases
(`RuntimeService.cpp:726`), and `CompanionSession::Tick` has the identical call.
Both must go.

`Forget()` exists to drop a stale intent across loading, area changes and
reconciliation; its three other call sites are legitimate. On anticipation
release, vanilla's own intent has not changed at all — only the mod's overlay
has. Forgetting it fabricates a `Decision` edge, which clears the player's
manual override and defeats the `Reasserted` suppression that exists precisely
to stop a re-stated decision from re-submitting.

With the call removed, the observer sees `previous == Unsealed == observed`
against a now-`Sealed` stable, so `decision` is false and the edge is
`Reasserted`. It still submits, which is correct — vanilla does want the helmet
off indoors — but it no longer wipes a deliberate player choice, and commitment
holds the submission for the window.

This correction is small and independently useful. It is the one piece worth
landing even if the rest of the design is rejected.

## Configuration

One new `ProtocolConfig` field, compared by the existing defaulted
`operator==`:

```cpp
double commitmentSeconds{ 2.0 };
```

It gets a settings key and a `SettingsBridge` reader, under **Automatic
motion**, as *Settle after an animated change* with a 0.0–10.0 range.

Zero is a true off switch, which is the second reason for collapsing to a single
window: there is no second deadline left to stay effective behind the player's
back. `CommitmentHolds` returns false whenever `m_config.commitmentSeconds <=
0.0`, tested on the config rather than on the stored deadline, so lowering the
setting to zero also releases a window that is already running instead of
waiting it out. `SetConfig` is called live from `ApplySettings`, so that takes
effect on the next tick.

The default is an estimate. It is a feel value and should be confirmed in game
before the number is treated as settled.

## Tests

The offline harness drives `protocol.Tick(Ctx(t))` with explicit times, so every
window is directly testable without the game.

New groups:

- commitment holds an automatic reversal, then releases it as animated motion;
- the deferral timeout does not fire during a hold, and no fallback is counted
  (the regression that matters most);
- `Manual` and `Critical` requests ignore commitment;
- an environment-class change, a change to `Unknown`, `Reconcile` and
  `ResetForLoad` each clear it;
- `FallBackToInstant` earns no commitment;
- a transition force-finished without its commit cue earns none, driven through
  both `Abort(true)` and the `runtimeSucceeded && IsSealed(target)` path in
  `OnSceneEnd`;
- `commitmentSeconds = 0.0` holds nothing, including a window recorded before
  the config was lowered;
- a renewed intent during the hold supersedes the pending reversal and starts
  nothing.

No test asserts that a same-class cell change preserves a window, since the
design no longer claims it.

One existing group changes semantically.
`TestCancelDepartureFinishesMotionBeforeIndoorRemoval`
(`test/ProtocolTests.cpp:515`) currently asserts that the indoor removal starts
at `t = 3.0`, immediately after the seal ends. It must assert instead that the
removal is held and starts once the window expires. Its `vanilla.Forget()` at
line 535 should also go, since the production call site it mirrors is being
removed.

Checked and unaffected: `TestAutomaticVanillaFlipTriggersRemovalAndEquip` passes
because its second beat follows an environment flip to exposed, which clears the
commitment inside `Tick`'s leading `SetEnvironment` call before the pending
request is evaluated. `TestArrivalPolicyIndependentOfPresentation` alternates
environments on a 10 s cadence. `TestDoorReturnCancelsDeferredAutomaticDecision`
never completes a beat, so nothing is committed.
`TestExposurePreemptsWithdrawnDeparture` reverses nothing — both targets are
`Sealed` — and its seal is critical.

## What this does not fix

Commitment **separates** the two beats of an abandoned glance; it does not
remove the second one. The sequence is still seal, wait, unseal. What changes is
that the wait makes it read as a decision rather than as a twitch, and that the
wait is long enough for a renewed intent to cancel the removal before it starts
— so a player who glances away and then heads for the door after all sees one
beat instead of three. Only renewed intent, or a trigger that does not fire on a
glance, eliminates the second beat.

Phase two has since landed in `DepartureIntent` and `DepartureTarget`: nearby
door discovery nominates an exit and sustained movement into the doorway confirms it, the dwell is
1.0 s, and **Seal before leaving for vacuum** turns the feature off. See
[anticipatory sealing](DEPARTURE_SEALING.md) for the thresholds. A glance that
never becomes an approach now starts nothing at all. Targeting has since been
removed entirely: looking around cannot cancel departure; retreating 1.5 m
from the closest point or turning movement aside does. A direct LOS check
rejects obstructed exits. The settle covers an abandoned approach.

The one-second query refresh now also rechecks obstruction clearance.

## Risks

- **A held removal is visible disagreement with vanilla.** For up to
  `commitmentSeconds` the player stands indoors with the helmet on while vanilla
  would have it off. Pillar 4 says nothing is at stake, so this is a looks
  question, not a safety one — but it is the change's main cost and should be
  judged in game rather than argued from the code.
- **The player and the companion hold independently.** Each has its own
  `Protocol`, so their windows run on separate clocks, and the companion's is
  additionally dropped at every cell boundary by the reconcile above.
  `CompanionStagger` already spaces the starts by 2 s; whether the holds also
  need coordinating is unknown until it is seen with a follower present.
- **A single window serves two different situations.** 2 s is chosen for the
  abandoned glance. The same number also governs an ordinary policy reversal,
  where a longer settle might read better. If in-game testing wants them to
  differ, the split should be along `IsAutomaticRequest` reasons rather than by
  reviving the departure-specific window, whose provenance problem is described
  above.
