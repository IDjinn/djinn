# Third-party content and references

## Icon and emoji sets

Vendored by `tools/icons/build_icon_sets.py` into `libs/icons_<set>/` (path data converted to the pack format of
`std::graphics::IconPack`; each library keeps the upstream `LICENSE` next to its sources). Versions are the npm
packages the data was taken from.

| Library | Set | Version | License | Site | Source |
|---|---|---|---|---|---|
| `icons_lucide` | Lucide (includes Feather icons, MIT) | 1.89.0 | ISC | https://lucide.dev | https://github.com/lucide-icons/lucide |
| `icons_tabler` | Tabler Icons (outline, filled) | 3.56.0 | MIT | https://tabler.io/icons | https://github.com/tabler/tabler-icons |
| `icons_material` | Material Symbols (outlined, weight 400; outlined and filled) | 0.50.0 | Apache-2.0 | https://fonts.google.com/icons | https://github.com/google/material-design-icons |
| `icons_phosphor` | Phosphor Icons (regular, bold, fill) | 2.1.1 | MIT | https://phosphoricons.com | https://github.com/phosphor-icons/core |
| `icons_bootstrap` | Bootstrap Icons | 1.13.2 | MIT | https://icons.getbootstrap.com | https://github.com/twbs/icons |
| `icons_heroicons` | Heroicons (24px outline, solid) | 2.2.0 | MIT | https://heroicons.com | https://github.com/tailwindlabs/heroicons |
| `icons_twemoji` | Twemoji graphics | 15.0.0 | CC-BY-4.0 | https://twemoji.twitter.com | https://github.com/jdecked/twemoji (fork of https://github.com/twitter/twemoji) |

Packages: https://www.npmjs.com/package/lucide-static, https://www.npmjs.com/package/@tabler/icons,
https://www.npmjs.com/package/@material-symbols/svg-400, https://www.npmjs.com/package/@phosphor-icons/core,
https://www.npmjs.com/package/bootstrap-icons, https://www.npmjs.com/package/heroicons,
https://www.npmjs.com/package/@twemoji/svg.

License texts: ISC https://opensource.org/license/isc-license-txt, MIT https://opensource.org/license/mit,
Apache-2.0 https://www.apache.org/licenses/LICENSE-2.0, CC-BY-4.0 https://creativecommons.org/licenses/by/4.0/.

Twemoji attribution (required by CC-BY 4.0): graphics copyright 2020 Twitter, Inc and other contributors, used under
CC-BY 4.0; changes: converted from SVG to the compact path pack (shapes turned into paths, numbers rounded to two
decimals; the few icons that use clip paths, masks or gradients were left out).

## Specifications the code follows

- Unicode emoji data and sequences: https://unicode.org/reports/tr51/ (UTS #51), https://unicode.org/Public/emoji/
- Grapheme clusters: https://unicode.org/reports/tr29/ (UAX #29); UTF-8: https://www.rfc-editor.org/rfc/rfc3629
- CSS color names and functions: https://www.w3.org/TR/css-color-4/
- OKLab / OKLCH: https://bottosson.github.io/posts/oklab/
- WCAG contrast ratio and relative luminance: https://www.w3.org/TR/WCAG21/#dfn-contrast-ratio
- Material 3 color roles (`ColorScheme`): https://m3.material.io/styles/color/roles
- SVG path data: https://www.w3.org/TR/SVG11/paths.html
