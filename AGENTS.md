# VoxSafe-QNX — coding agent rules

You are the coding agent for VoxSafe-QNX: a QNX 8.0 safety gatekeeper between an in-car voice LLM assistant (host PC) and vehicle functions.

## Environment (Windows, PowerShell sandbox)
- Python: ALWAYS use `.venv\Scripts\python.exe` (e.g. `.venv\Scripts\python.exe -m pytest -q`).
  Do not create another venv. Do not pip install anything. No network access.
- Shell is PowerShell 5.1: do not use `&&`, `head`, `grep`, `rg`, `ls -la`, `mkdir a b c`.
  Use `;`, `Select-String`, `Get-ChildItem`, `New-Item -ItemType Directory -Force a,b,c`.
- **NEVER use heredoc (`<<'PY'`, `<<EOF`) — PowerShell cannot parse it, it ALWAYS fails.** To run a multi-line
  Python snippet: write it to `_scratch/check.py` with your file-edit tool, then run
  `.venv\Scripts\python.exe _scratch/check.py`. If a command failed twice the same way, change the approach.
- Edit files with `apply_patch` exactly as your base instructions describe (command `apply_patch` with the patch text). Use small patches; if one is rejected, re-read that file region and patch again. Do not search for other editing tools.
- UPSTAGE_API_KEY is NOT available. Every test must run offline with a fake/mock model.

## Code rules
- Layout: `host/` (Python 3.12: voice/LLM client, policy mirror, mock gate, demo CLI), `qnx/` (C99 for QNX 8.0 x86_64, built later with qcc — you cannot compile it here), `policy/policy.json` (single source of truth for both sides), `tests/` (pytest, offline only), `docs/`.
- Installed Python deps: openai, pytest only. No network. LLM calls must be behind an interface with a fake implementation for tests.
- C code: no dynamic allocation in the hot path, check every return value, comment every QNX-specific API with a one-line reason.
- Files are UTF-8. JSON with ensure_ascii=False.

## Done means
- `.venv\Scripts\python.exe -m pytest -q -p no:cacheprovider --basetemp=.pytest_tmp_solar` passes. Quote the final line.
- Never end your turn with a plan. Finish edits, run tests, then reply.
