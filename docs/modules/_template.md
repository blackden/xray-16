# Module: <name> (Layer L<0–4>)

## Purpose
<2–3 sentences: single clear responsibility.>

## Allowed Dependencies
- Lower layers: `<e.g., L0: core, math>`
- External libraries: `<e.g., OpenAL Soft>`
- Forbidden: <explicitly note peer/upward layers>

## Public Contract (`include/<module>/`)
- `<Header.hpp>`: `<IInterface>` — <short role>

## Invariants & Ownership
- <threading model, lifetime/shutdown order, memory ownership>

## Verification
- Unit tests: `ctest -R <module>`
- Live oracle (if applicable): <golden save(s)>
