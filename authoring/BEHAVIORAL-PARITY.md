# Helmet route behavioral parity

## Offline numeric result

The temporary Studio parity test compared every generated action and cue mark with
the two retired hand-authored scene documents. It passed and was removed after the
sign-off run, as planned.

| Mark group | Generated change from the retired documents |
|---|---:|
| Equip and unequip prop destroys | +33.00 ms |
| Finite-hold prop destroys | +23.03 ms |
| Legacy `0.97` hold/resume cues | +7.52 ms |
| Every other action and cue | At most 0.0005 clip fraction |

The destroy changes come from the canonical `eventFrame + holdFrames` calculation
and preserve the required renderer overlap. The hold/resume change is the canonical
integer-frame representation of the authored mark.

## Live A/B checklist — pending

The old and generated packs use the same cue namespace and cannot coexist. Test each
one in an otherwise identical MO2 profile, restarting the game between profiles:

1. Automatic seal from the persistent stow.
2. Seal directly from an active helmet hold.
3. Automatic unseal through the native stow handoff and settle.
4. Manual unseal into hold, followed by timed stow.
5. Stand-alone helmet-hold gesture.
6. Save and load while the hold is active.

For every case, retain the SFSE log cue-dispatch lines and visually confirm there is
no frame where both the equipped helmet and the proxy are absent. Profile A is the
retired two-document pack; Profile B is the generated five-scene pack.

No live A/B run, MO2 deployment, or game launch has been performed for this
migration. That runtime sign-off remains pending explicit authorization and test
execution.
