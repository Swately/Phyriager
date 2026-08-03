# Phyriager

**An openly-declared LLM bot that plays Minecraft as a companion player.**

Phyriager connects to a Fabric server like any other client. It survives on its own,
works through the advancement tree as its own curriculum, and accepts tasks from
authorized players in chat — "help me gather wood" is executed end to end, including
its own hunger, light and gear along the way. If it needs something it cannot get by
itself, it asks for it.

It plays **honestly**: it perceives only what a connected player's client legitimately
receives, and it acts only through the normal player-input channel. No `setblock`, no
teleport, no `give`, no reading the server's entity list. Those limits are mechanical,
not promises — see [`docs/VISION.md`](docs/VISION.md), the governing contract.

**Status: `0.1.0-experimental`, and the honest version of that word.** The port to
Minecraft 26.2 and the network-client architecture are in progress; the mod builds but
has not been validated live on a server. Do not expect a working bot from a `git clone`
today. What this repository is right now is a working brain, a working mod for the
previous architecture, and an unusually complete record of how it got here.

- **Licence:** MIT
- **Target:** Minecraft Java Edition **26.2**, Fabric
- **Requires:** JDK 25 · CMake + Ninja + a C++23 compiler · Python 3 · an LLM endpoint

## How it is put together

Three processes, deliberately separated:

| Piece | What it does |
|---|---|
| **The mod** (`mod/`, Java/Fabric) | A thin, fixed tap. Publishes gated perception and applies the brain's command as real player input. Owns **no** decision logic. |
| **The brain** (`brain/`, C++23) | Perceives → plans → acts. Pathfinding, world graph, persistent voxel memory, survival drives, verification of every outcome against the game. |
| **The LLM** (`tools/llm_router.py`) | Deliberation only. A router that keeps cheap/local work local and escalates real decisions, under a hard spend cap. |

The two processes talk over shared memory with a versioned ABI that refuses to attach
on drift. The brain can be rebuilt and restarted without touching the running game.

**The LLM is not in the motor loop, on purpose.** A session run with every LLM endpoint
dead still explored, dug to plan, mined and crafted — the moment-to-moment competence
is the deterministic C++ layer. The model is for deciding *what* to do, not for walking.

## If you run this on a server with other people

Read [`docs/VISION.md`](docs/VISION.md) §5 before you do. Two things you are agreeing to:

- **Chat is untrusted input.** Players are ranked on an authority ladder keyed by UUID;
  the default for anyone unlisted is **T0 — their chat is heard as ambient world sound
  and is never executed as an instruction.** This matters: the bot has full actuation,
  so "just let anyone command it" is a real hazard, not a convenience setting.
- **Chat that enters the prompt leaves your machine** toward whichever model provider
  you configure. Tell your players a bot is listening.

No authority level — including the owner's — can authorize the bot to cheat, to act
outside the player-input channel, or to fight another player. PVE-only is a permanent
scope wall, not a setting.

## Where to read

1. [`docs/VISION.md`](docs/VISION.md) — objective, honesty frontier, trust boundary. Everything else is subordinate to it.
2. [`docs/PERCEPTION_CONTRACT.md`](docs/PERCEPTION_CONTRACT.md) — the exact fields the mod delivers and why each one is fair.
3. [`docs/PHYRIAGER_LOGBOOK.md`](docs/PHYRIAGER_LOGBOOK.md) — the honest record: what was measured, what failed, what was decided and why.
4. [`docs/planning/SERVERBOT_MASTER_PLAN.md`](docs/planning/SERVERBOT_MASTER_PLAN.md) — the current work and its gates.

## On claims

Every claim here carries its verification level, and the failures are written down next
to the wins — the logbook exists for that. "Builds" is not "tests pass" is not
"validated live", and where nothing was measured it says so. If you find a claim in
this repository that reality does not support, that is a bug and it is worth reporting.
