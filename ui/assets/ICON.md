# Omaroom app icon (2026-09-27)

The chamfered O and R share an upright. Two horizontal rails form the R bowl,
and a descending leg distinguishes the renamed product. The accent tile,
near-black glyph, rounded corners and heavy geometric style are preserved.

`packaging/omarchy/omaroom.svg.tpl` is the source of truth, retaining Omarchy's
`{{ accent }}` and `{{ background }}` tokens. `render-icons.sh` substitutes
Last Horizon accent (#b59790) and background (#0c0b0c), then renders all seven
hicolor PNG sizes. The symbolic SVG uses the same paths with `currentColor`.
The executable theme hook regenerates installed icons after theme switches.

Earlier candidates remain under `ui/assets/candidates/` for reference;
they are not installed. Production icons and the desktop entry use `omaroom`.
