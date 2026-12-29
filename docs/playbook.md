# Playbook — LightMonitor

Dated learnings and findings from iterations to avoid repeating mistakes.
Newest first; one entry per line, 1-2 lines max: `- YYYY-MM-DD — finding/lesson`.

- 2026-12-29 — LightMonitor paints with GDI + a per-repo icon font: resolve Segoe Fluent Icons then MDL2 Assets (never let `make_font_weight` fall back straight to Segoe UI for glyph roles), and keep derived hover/edge colors in `load_theme_mode` tokens instead of `RGB()` in paint.
- 2026-12-29 — Never mix effective `g_dpi` client scaling with real monitor DPI in `AdjustWindowRectExForDpi`: compute outer rect with the same effective DPI (`window_rect_for_client_logical`) or captions/frames mismatch whenever resolution-adaptive scaling is active.
- 2026-12-29 — On Win11 a PerMonitorV2 `WS_THICKFRAME` window gets thicker non-client frame/caption than a fixed `WS_CAPTION|WS_SYSMENU` window (measured nc top 31 vs 26 px at 96 DPI); keep sibling app windows on the same style family when their title bars must match.
