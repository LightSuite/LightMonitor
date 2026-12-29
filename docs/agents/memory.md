# Agent Memory — LightMonitor

Floating memory: newest entries first. Format: `date | user intent | summary of work done | commit`.
Keep at most 30 entries; archive older entries under `docs/agents/history/`.

- 2026-12-28 | Fast LightLink command polling | `TIMER_LINK` 300→150 ms visible and 1000→250 ms hidden so Suite brightness/contrast sliders apply promptly (publish stays dirty-checked); TESTS_OK passed=11, build green, v1.4.0 setup installed hash==build (`748224D5…DECA`), PID 10828 | pending
- 2026-12-28 | Install hardening + device check + in-app updater + Settings style pass | v1.4.0; app manifest asInvoker+PerMonitorV2, full `-static` links + runtime DLL import guard, all-users shortcuts/legacy cleanup/app skips per-user links when all-users exist, unattended self-elevation, `InstallLocation`, startup stale-update cleanup; Settings window restyled to LightAPO tokens/fonts/cards/buttons (560x440, device readiness + DDC/VCP probe + repair hint, Check -> Download & Install with SHA-256 BCrypt verify, setup `--unattended` or portable helper fallback, DEV network wall); fixed updater download parent-dir creation; tests passed=11, flows 9 incl. settings-updater, renders 64 incl. 16 settings; added `LightMonitor-cli.exe` icon/version RC so taskbar/exe icon is never generic; `scripts\release-local.ps1` packaging/self-elevating install (WaitForExit, no process-tree hang); publishing v1.4.0 release | pending
- 2026-12-28 | Docs/harness sweep | Removed legacy handoff/archive docs; baseline green: TESTS_OK passed=7, render failures=0, FLOWS_DONE runs=8 failures=0 | pending
- 2026-12-27 | Create repo-specific agent rules after global rules reset | Added `AGENTS.md` and `docs/agents/memory.md`; legacy handoff docs removed later | pending
