---
name: Task Brief
about: Groomed work item mapped to a Milestone (M0-M5) and module layer (L0-L4)
title: '[M<X>.<Y>] <short imperative summary>'
labels: ''
assignees: ''
---

## Goal
<1–2 sentences describing the exact outcome.>

## Scope & Module Layer
- Milestone: M<X> (<task ID from ROADMAP.md>)
- Target module(s): <e.g., L2: audio (`src/audio/`)>
- Out of scope: <explicitly state what NOT to touch>

## Acceptance Criteria (DoD)
- [ ] <concrete behavioral/architectural check>
- [ ] `arch-ratchet` passes (no metric increase)
- [ ] `CTest` passes on `forge` (`linux-headless-debug`)
- [ ] Module passport `docs/modules/<module>.md` created/updated (if contract changed)

## Verification Level
- [ ] Level A (`forge` + dual CI) — eligible for `gate:auto-merge`
- [ ] Level B (`air15` targeted saves: <list 1–2 golden saves>)
- [ ] Level C (full Milestone closeout)
