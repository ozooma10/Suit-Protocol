# Hair-only fade investigation, 2026-10-17

> **Superseded the same day.** A working hair-only fade now ships in
> `src/Integration/HairModelFade.*`: the renderer's actor fade reads the
> geometry's *Model* row, not material opacity, and only re-reads the
> geometry-to-Model link when the scene binding changes. See
> `docs/IMPLEMENTATION_STATUS.md` ("Hair-only fade local test build") and the
> OSF RE module `rendering.hair_model_fade`. The archived material probe below
> remains a valid negative result for the controls it tested.

Result: **no working fade through the tested native material controls** on
Starfield 1.16.244.0. Do not deploy this probe as a visual fix. The ordinary
hood-free, hair-visible scene package remains unchanged.

The patch contains the isolated experiment, including version/slot gates,
native OverallAlpha and AlphaTestRef bindings, geometry material refresh,
readback logging, restoration, and a positive hair-culling control. It is
archived rather than compiled into the normal plugin. It was exercised on
the vanilla `Human_Male_Hair_Messy_Business` mesh; long female and modded hair
were not tested. This does not establish that every possible shader solution
is impossible.

## Observed result

| Test | Native result | Inspected rendering |
| --- | --- | --- |
| OverallAlpha 0.5 | First probe, no detailed value log | Hair remained opaque |
| OverallAlpha 0.0 | Setter success and exact getter readback | Hair remained opaque |
| AlphaTestRef 0.8 and 1.1 | Setter success and exact getter readback | Hair remained opaque |
| Above controls plus geometry material refresh | Valid renderer geometry handle | Hair remained opaque |
| APP_CULLED on the same selected geometry | One owned visibility override | Only scalp hair disappeared; body/head remained visible; no hood |
| Restore | Material restore and 1/1 visibility restore succeeded | Hair returned; no hood |

The successful culling control distinguishes a correct visible-hair target from
an ineffective material fade. The cause of the shader's unchanged output is
unresolved. A custom hair material/shader or another renderer mechanism would
need separate investigation and visual proof.

## Evidence

Primary static/game facts are in the OSF RE module
`rendering.hair_material_fade` under `tools/ghidra/context_repo/modules`.

Local source/decompile and binary archives:
`build/hair-fade-investigation/`, especially `final-probe/`.

Disposable background runs under `build/arrival-acceptance/artifacts/`:

- `20261017-143328-913-SuitProtocolArrival`: baseline; request file was added
  after launch and was not visible in MO2's initial mapping. No fade conclusion.
- `20261017-143524-445-SuitProtocolArrival`: active half/zero-alpha probes.
- `20261017-143913-206-SuitProtocolArrival`: exact native readback, threshold
  comparison, material restoration.
- `20261017-144420-473-SuitProtocolArrival`: explicit renderer refresh, positive
  culling control, final restored capture and stable UNSEALED protocol state.

No keyboard, mouse, or focus recovery was used. The final session was closed by
the ownership-aware runner. Ordinary MO2 Suit Protocol binaries/assets were
not replaced by the probe.

## Reproducing the experiment

Use an isolated checkout and disposable profile. Review `probe.patch` against
current sources before applying; it is a research snapshot, not maintained
production integration. Build with explicit `COMMONLIBSF_PATH`,
`xmake f -m releasedbg -o build/revival --hair_fade_probe=y`, then
`xmake build -y "Suit Protocol"`.

Stage DLL/PDB only in the private harness mod. Stage the request file before
launch at its `SFSE/Plugins/SuitProtocol/hair-fade-probe.txt` path. Each request
is two numbers: a new positive request ID and the probe value. Negative value
restores; 0..1 sets OverallAlpha; 2..3.1 sets AlphaTestRef to value minus 2;
4 runs the culling control. Restore between control types, and before closing.
The frame-drain polling entrypoint exists only with the probe build define.

Known experiment limits: exact BSGeometry type only; material-handle replacement
within a retained geometry is refused rather than reacquired; no load/interrupt,
other-actor isolation, long-hair, or shader-variant acceptance. Do not turn these
probe controls into a public API without completing those contracts.
