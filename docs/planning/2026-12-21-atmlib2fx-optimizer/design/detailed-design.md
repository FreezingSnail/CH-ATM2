# CHGame native tracker optimizer

## Overview

Put a host-only C++17 finalization stage in ch-atm-fx. Coreward is the first consumer. This checkout owns the optimizer and the compact-stream demo. Leave its playback code unchanged.

## Detailed requirements

- Run automatically on every native tracker compilation. Accept both newly emitted native bytes and existing compiled C++ score objects. Preserve sources, names, timing metadata and playlist order.
- Emit standard four-channel full scores with no player changes, extra runtime RAM or growth per score. Verify each result before publishing it.
- Preserve sample values, per-channel volumes, cues, tempo, activation and loop or stop timing. Respect playback limits and measure real-time behavior separately.
- Reproduce the twelve-track experiment. Target 11,038 gameplay bytes from 17,444 and 1,024 title bytes from 1,351. Report differences by song. These are benchmark targets, not evidence of savings in a particular build.

## Architecture overview

```mermaid
flowchart LR
  A[Existing C++ objects] --> H[Game host adapter]
  H --> F[AtmFx finalizeNative]
  N[New native compiler output] --> F
  F --> G[Generated score header]
  G --> B[Firmware]
```

## Components and interfaces

Proposed host API in ch-atm-fx tools/tracker, outside Arduino src. finalizeNative accepts a name, immutable byte span expressed as pointer and size, and a playback verifier. Return owned bytes and a report or a diagnostic. Never retain caller pointers. A batch driver stages the entire output and publishes only after all songs pass. Report original and emitted lengths, pattern counts, maximum call depth, peak shared commands and tick, rejected rewrites, verification coverage and status. Exclude timestamps and absolute paths.

Coreward already has C++ arrays and a playlist. Add a host translation unit including the original headers and a separate title descriptor. Feed each object's address and actual size to the API. Generate arrays with matching symbols and tick constants. Share the playlist definition across source and generated builds, with mutually exclusive includes. Keep title separate so measuring gameplay does not add title playback. Check the link map for duplicate data.

Wire finalization into the game's tracker generation target and dependencies of score-consuming builds. Track source headers, theme generation, adapter, tool and player versions. Allow ordinary firmware builds to consume current generated headers. Provide a regeneration check for CI. Keep the tool location configurable. No separate optimization step for composers.

```mermaid
flowchart TD
  Driver --> Parser
  Parser --> Rewriter
  Rewriter --> Serializer
  Serializer --> Verifier
  Parser --> Verifier
  Verifier --> Driver
  Verifier --> Mixer[Host build of target player]
```

## Data models

Use the local command width definitions. Read format 0x03, count 1–255, absolute little-endian offsets, channel count 4 and four entry indices. Bound the whole input to 65,535 bytes. Store original bytes, logical patterns with stable IDs, ordered whole commands with operands and source positions, and typed entry, call, repeat and loop references. Distinguish loop restart roots from call edges. Validate targets and termination. Never treat operand bytes as commands. Preserve aliases or decline rewriting unfamiliar layouts.

Compute maximum depth from every entry and loop root, including all incoming paths. Reject recursion and depths beyond two calls. Model each repeat as operand plus one plays. Check against the target interpreter for short and long delays including 65,536 ticks. Count every fetched command across all channels, including returns and both passes of same-tick restart. Limit is 64 per tracker tick.

## Rewrite and verification flow

```mermaid
flowchart LR
  Input --> Validate --> Baseline
  Baseline --> Propose --> Serialize --> Check
  Check -->|safe and smaller| Accept --> Propose
  Check -->|reject| Next[Next candidate] --> Propose
  Propose -->|exhausted| Compare --> Publish
```

1. Preserve the original as incumbent. Canonicalize identical patterns bottom-up, rewriting all references. Fold adjacent identical calls within the repeat limit of 256. Never merge solely on hash equality.
2. Index repeated sequences of whole commands across patterns and channels. Start with straight-line runs bounded by control flow, cues and pattern ends. Permit extracting inside existing callees when depth allows. Then consider sequences containing calls after checking the resulting graph. Reuse matching existing subpatterns where possible.
3. Select disjoint occurrences per candidate, including separate subsets for depth-constrained callers. Estimate new-pattern savings as kL − (L + 3 + 2k) for k uses of L bytes. Account for runs folded into repeats. Rank by net serialized savings with stable ties by depth, original position and bytes. Rebuild indices after each accepted edit. Stop when no safe improvement remains. Bound search work deterministically and report truncation.
4. Reparse candidate bytes. Compare ordered expanded commands by tick and channel with control operations normalized, retaining effects, cues and global ordering. Check entry and restart behavior through termination or recurrence of complete tracker scheduling state. Include pending delays, counters, active channels, loop targets and rate. If recurrence cannot be established within a documented work bound, decline the rewrite. A finite audio trace alone cannot prove indefinite equivalence.
5. Render original and final bytes from identical fresh player and oscillator states in separate runs. Compare every integer sample and every channel volume at each harness tick, cue reads, rate, active/error transitions and end times. Cover a finite song through stop or intro plus two loop traversals, including restart. Use Coreward's vendored player for its acceptance run. Compare binary payloads separately from the score-size line in levels files. Report first difference with song, sample or tick, channel and values.

## Error handling

Malformed input, invalid baseline playback, verifier failure or any final mismatch fails compilation without replacing existing artifacts. Reject unsafe or unprofitable proposals locally and continue. For valid inputs with no proven improvement, emit original bytes and a reason. Fail closed if baseline validity cannot be determined. Write temporary outputs under build and replace the generated artifact only after batch success.

## Testing strategy

Use permanent framework-free native tests under tst and Make targets. Exercise exact boundary values, overlapping matches, nested calls, loop-only roots, malformed offsets, unsupported opcodes, deterministic output and atomic failure. Compare all twelve originals independently with emitted scores. Benchmark worst observed ISR cycles and deadline misses on CHGame under representative gameplay and forced peak ticks. At 16 kHz each sample has 62.5 microseconds. Require zero missed deadlines and measured worst time below the period including other interrupt work. Record margin and instrumentation cost. A command-count pass alone cannot approve device rollout.

## Appendices

### Technology choices

C++17 matches AtmFx's host harness and can consume macro-defined scores directly. Build player C sources with the existing C compiler. Keep host instrumentation outside release firmware.

### Research findings

See [pipeline](../research/pipeline.md), [execution constraints](../research/limits.md) and the [reported corpus](../rough-idea.md).

### Alternatives

Source rewriting would require separate macro and generator logic. Unbounded expansion can explode on repeated calls. Start with bounded graph rewrites and use measured gaps to decide whether selectively inlining existing bars unlocks enough additional savings.
