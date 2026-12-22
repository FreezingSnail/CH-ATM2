# Native execution constraints

Both the [library](../../../../../AtmFx/src/atmfx/tracker.inc) and [game copy](../../../../../ch-crystal-jam/CHCrystalJam/src/vendor/AtmFx/atmfx/tracker.h) allow entry plus two calls. All four voices share 64 decoded commands per tick, including same-tick loop restart, calls and pattern ends. Count each executed end on repeats. Encoded repeat count is plays minus one. Preserve delay semantics including the 65536-tick case.

[Full format](../../../../../AtmFx/README.md) costs 7 + 2N header bytes for N patterns. For k disjoint uses of L bytes a fresh phrase saves kL − (L + 1 + 2 + 2k) before repeat folding. Recompute serialized savings after remapping every entry, call and loop index. Respect byte counts and 16-bit score length. Check depth across all callers.

Command count bounds execution but does not prove timing. Measure worst interrupt duration and missed deadlines on device under game load, including loop boundaries, against original and sample period. Record board, clock and build flags.
