# slaw

SuckLess AI Wrapper (slaw) glues [lchat](../lchat) to an OpenAI-compatible HTTP API. It exposes the familiar `in`/`out` FIFO contract so any ii-style frontend can tail the assistant stream while user keystrokes stay responsive.

## Features
- fifo/session management under `$XDG_RUNTIME_DIR` (or `/tmp`)
- JSON request builder with tiny history buffer backed by `config.h`
- command transport that shells out to `curl` for HTTPS so no heavy SDK is required
- `/reset`, `/system`, `/model` control messages routed through the same fifo
- persistent plain-text history log per session for piping into `dmenu`, `awk`, etc.

## Build
```
cp config.def.h config.h    # edit as needed
make                        # produces ./slaw
make PREFIX=/usr/local install
```
Dependencies: ANSI C toolchain and `curl(1)` in PATH (default transport calls `curl -sS ... --data-binary @-`). For local libgrapheme builds uncomment the hints in `config.mk`.

## Usage
```
export SLAW_API_KEY=sk-your-token
slaw -s default &
lchat -i "$XDG_RUNTIME_DIR/slaw/default/in" \
      -o "$XDG_RUNTIME_DIR/slaw/default/out"
```

Key CLI flags:
- `-s session` choose/initialize a fifo directory (default `default`)
- `-d dir` override runtime root (falls back to `$XDG_RUNTIME_DIR`, then `/tmp`)
- `-t transport` select another entry from `transports[]` in `config.h`
- `-m model` temporary model override (also available via `/model foo`)
- `-S prompt` override the compiled-in system prompt
- `-n` dry-run mode (echoes replies without network access)
- `-q` suppress the default local echo if another frontend already shows your keystrokes
- `-N nick` rename the assistant tag in `<session>/out` so multiple models stay distinguishable

Commands typed in lchat (or written to the fifo) that begin with `/` are intercepted:
- `/reset` drop history but keep the active system prompt
- `/system <text>` hot-swap the system prompt and reset context
- `/model <name>` set a new model override (until reset or program exit)
- prefix literal slashes with `//` to forward them to the LLM.

Each assistant response lands in `<session>/out` (tailed by lchat) and every turn is mirrored to `<session>/history` in `role<TAB>text` format so scripts such as `slaw/tools/slaw-dmenu` can replay grounds. Customize transports, temperature, or token caps in `config.h`, recompile, and keep the binary tiny in the suckless spirit.

