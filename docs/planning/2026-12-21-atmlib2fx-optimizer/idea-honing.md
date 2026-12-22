# Decisions

Planning only. Research upstream ATMlib2FX and AtmFx first.

## Target platform

User direction — focus on CHGame. Arduboy has little remaining need for condensed tracker scores.

Proposed ownership — CHGame ch-atm-fx hosts a reusable native flash score optimizer. Coreward provides the first integration and benchmark corpus. Exclude Arduboy, compact FX streams, SD playback and runtime changes.

## When does optimization run?

User decision — automatically when compiling into tracker format. Treat native score serialization as the integration point. Keep the original bytes available to the host verifier. Normal firmware builds consuming generated headers need no optimizer invocation.

## Which inputs are supported?

User decision — support existing hand-authored scores and newly compiled compositions through the same automatic stage. Preserve editable source files.

User confirmed requirements complete and authorized detailed design and implementation planning.
