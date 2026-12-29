# AGENTS.md

## What this repo is
- **Design-stage only**: no source code, build system, CI, or tests are checked in yet. Do not invent build/test/lint commands.
- Product: **BitSquash** — a cross-platform desktop ZIP/archive manager (planned: Qt 6 Widgets + C++20, `libzip` primary; see `Architecture_Design.md`).

## Key files (read these first)
- `Architecture_Design.md` — source of truth for planned architecture, module boundaries, phasing, and technical decisions.
- `bitsquash-mockup.html` — self-contained UI design handoff/spec (open in a browser; no network). **Read the JSON block `#bitsquash-spec` first** (it holds decisions, open questions, and per-screen purpose/features). Screen markup is generated in the final `<script>` via `add(G, id, title, purpose, features, render)` calls; state lives in `const S = ...`. The file is large (~155KB) — grep for anchors like `bitsquash-spec`, `const S=`, `add(G,` or a screen id instead of reading it whole.

## Facts to preserve / gotchas
- Naming is inconsistent inside `Architecture_Design.md`: the app is **BitSquash**, but examples/structure still say `ZipForge`/`zipforge` (project dir, CLI name, menu strings). Treat **BitSquash** as the product name; resolve the ZipForge leftovers deliberately when implementation starts (don’t propagate both).
- `Architecture_Design.md` says “This document lives here” as `docs/architecture.md`, but it currently lives at repo root as `Architecture_Design.md`.
- Planned structure (when code is added): core app in `src/` (`engine/` = pure C++/no Qt ZIP logic, `core/` services/jobs, `ui/` Qt Widgets, `platform/` abstractions), thin platform extensions in `extensions/` that call a CLI/IPC — never put heavy ZIP logic in extensions.
- Planned dev order / constraint: **macOS first**, then Windows, then Linux GNOME (Nautilus), then Linux KDE (Dolphin). Do not implement Windows/Linux extensions until the macOS core and CLI interface are solid (per architecture doc).
- `.gitignore` is pre-seeded for native outputs (`*.exe/*.dll/*.pdb/*.o/*.obj`, `/bitsquash`, `.blood/`). No package manifests/lockfiles exist yet.
