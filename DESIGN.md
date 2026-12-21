# Design: Industrial mono · operations cockpit

Dense, flat, information-forward monitoring workspace for an IoT room system.
The aesthetic copies the logic of an operations cockpit (Power BI style report
canvas): one charcoal canvas, a clear report grid, tabular numbers, one gold
signal accent, and colour reserved for meaning (alerts, status).

## Palette (3 hues max)
- Dominant: `#15181d` canvas, `#1c2027` panel, `#232833` raised control
- Neutral ramp: `#0f1216` → `#3a4250`, cool gray; text `#e8ecf2`, muted `#8f99a8`
- Accent: `#f2c811` (single signal gold; ≈10% of surface, used for active state, focus and the temperature series)
- Semantic: success `#3fb984`, warning `#f0a33a`, error `#e5484d`, info `#5aa9e6` (separate from the accent, used only for state)

## Type
- Display / numerals: Bahnschrift (DIN-like condensed), weights 600–700; fallback "Segoe UI"
- Body: "Segoe UI", system-ui, 16px minimum for prose, 13–14px in dense controls with 1.45 line-height
- Data / labels: ui-monospace, "Cascadia Mono", Consolas; tabular numerals on every metric and axis
- Scale ratio 1.25: 12 / 14 / 16 / 20 / 25 / 31 / 39

## Form
- Radius: 2px (visual panels, inputs, buttons — flat report look), 0 for chart frames
- Spacing: 8pt grid, half-step 4px for icon gaps and dense rows
- Elevation: none — flat surfaces separated by background steps; shadow only on the toast
- Borders: hairline `#2a303a` only on the report canvas panels (deliberate: they are the visual frames)

## Motion
- Personality: brisk, mechanical
- Durations: 120ms hover / 160ms active, ease-out; chart updates cross-fade
- Reduced motion: `prefers-reduced-motion: reduce` disables pulse and transitions

## This design will NOT use
- No blue-to-purple gradients or neon cyan on navy
- No gradient text on headings or metrics
- No rounded-3xl floating cards with big soft shadows
- No pill badges everywhere; only compact square status chips
- No glassmorphism on panels
- No stock icons as decoration — icons are small and annotate labels only
