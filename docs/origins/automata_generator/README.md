# Origin — the automata practice behind the routine-catalog idea

**What this is:** a university exercise (Teoría Computacional, Eduardo Ramos Mendoza), archived
here on 2026-08-05 because it is the documented origin of a design direction Phyriager is likely
to take: [`../../planning/ROUTINE_AUTOMATA_MASTER_PLAN.md`](../../planning/ROUTINE_AUTOMATA_MASTER_PLAN.md).

**Status: `origin document`. Not a dependency, not a base to extend, not built by anything.**
Nothing in Phyriager includes or links it. It is kept because the operator's invested time is
itself evidence, and because the idea it carried turned out to be a good one.

## What it does

`practica5_teoria_computacional.c` is a **DFA recogniser**. It reads `Configuracion.txt` — states,
alphabet, initial state, final states, then transitions as `(from, symbol, to)` triples — walks an
input string one character at a time printing the trace `d(q,a,q')`, and reports **accepted** or
**rejected**.

The PDF is the accompanying practice report.

## Why it is archived rather than extended

The *concept* carried forward; the *code* did not, and it is worth writing down why so nobody
mistakes this for a starting point later:

- States and alphabet symbols are single `char`s.
- `temp = malloc(...); temp = *r;` appears in nearly every function — it allocates and then
  immediately overwrites the pointer, leaking on every call.
- `cadena = malloc(sizeof(char))` followed by `scanf("%s", cadena)` is a one-byte buffer taking
  unbounded input.
- `Desplazamiento` is declared to return `char` and has paths that return nothing.
- `system("pause")`; no error handling on `fopen`.

As a course exercise it is fine. As a foundation it is not, and pretending otherwise would cost
more than starting clean.

## What DID carry forward

The mental model, which is the part that matters: **states, transitions, an initial and final set,
and an external configuration that describes the machine without recompiling it.** That last
clause is the whole idea — it is what closes the gap in Phyriager's growth cycle between N1
(the LLM combines existing routines) and N3 (a new routine is written in C++ offline and the brain
is rebuilt).

Two things were learned in the 2026-08-05 evaluation and belong here rather than only in the plan:

1. **A recogniser is the wrong shape.** A DFA decides whether a string belongs to a language. A
   routine has to *act*. The right shape is a Mealy-style controller — output on transitions —
   over perception predicates, not character comparison.
2. **The strongest argument for the whole direction was not the one that motivated it.** It was
   not "a format the LLM finds natural". It is that a declarative automaton is **statically
   verifiable**: you can walk its transitions and prove it only reads the perception contract and
   only emits player actions. That is precisely what `VISION.md`'s routine-admission gate demands
   and what LLM-generated code (Voyager's approach) cannot give you.

## Provenance

Operator conversation, 2026-08-05. Originally sat at `projects/Phyriager/generador_automatas_base/`;
moved here so the repository's live tree contains only live things, and the record survives intact.
