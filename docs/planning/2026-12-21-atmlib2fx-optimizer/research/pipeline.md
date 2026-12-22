# Native pipeline findings

Target CHGame native flash scores only. Propose a host C++ tool in ch-atm-fx, with tests in tst/tracker_tests.cpp. Use the local command definitions and tracker semantics. Keep the demo, compact streams and Arduboy tooling unchanged.

[Drift](../../../../../ch-crystal-jam/CHCrystalJam/src/music/drift.hpp) uses C++ macros. The [theme generator](../../../../../ch-crystal-jam/CHCrystalJam/tools/music/themes.py) covers only part of the corpus. A host C++ exporter can read compiled score objects from both paths without parsing source or shipping originals alongside output.

```mermaid
flowchart LR
  Macros --> Export[Host C++ export]
  Themes --> Export
  Export --> Full[Native 0x03]
  Full --> Optimizer --> Candidate
  Full --> Compare[Host mixer comparison]
  Candidate --> Compare
  Compare --> Device[Timing and link checks]
```

The [game harness](../../../../../ch-crystal-jam/CHCrystalJam/tst/music.cpp) checks repeat volumes and cue timing. Capture both passes for baseline and candidate from identical fresh state. Compare every sample, four volumes per tick, activity and cues including restart. The levels file starts with the score size. Compare its payload separately.
