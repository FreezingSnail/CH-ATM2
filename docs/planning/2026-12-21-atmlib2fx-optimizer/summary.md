# CHGame tracker planning handoff

The proposed ch-atm-fx host compiler automatically optimizes native scores from both existing C++ compositions and new compiler output. Coreward supplies the first twelve-track integration. No changes to playback, Arduboy or compact export are planned.

- [Prototype and byte targets](rough-idea.md)
- [Confirmed decisions](idea-honing.md)
- [Pipeline research](research/pipeline.md)
- [Player limits](research/limits.md)
- [Detailed design](design/detailed-design.md)
- [Six implementation increments](implementation/plan.md)

Begin with lossless pass-through and a baseline export. Establish the verifier before enabling reductions, then add deduplication and phrase extraction. Integrate automatic generation and qualify on device before switching firmware. The host API, build wiring and search strategy are proposals. Actual savings, compile cost and device headroom remain unmeasured.
