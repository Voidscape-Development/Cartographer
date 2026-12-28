# Cartographer

An OBS Studio plugin that renders stylized, poster-like maps of any place into a **Map** source. Maps are drawn by
[MapLibre Native](https://github.com/maplibre/maplibre-native) from OpenStreetMap vector tiles and cached as textures,
so they cost nothing to show once rendered. The concept is inspired by [Terraink](https://github.com/yousifamanuel/terraink).

## Features

* **Map source** with a dedicated editor (source properties → *Open Map Editor…*) and a live preview
* Place search, or drag / scroll the preview to frame the map; rotation and tilt
* Ten built-in themes, per-layer colors, layer toggles and road width; save and load themes as JSON
* Optional poster text (title, subtitle, coordinates), any installed font, transparent background
* Labeled markers (right-click the preview)
* Optional slow pan / zoom motion
* Persistent tile cache, so maps re-render instantly and keep working offline

## Data and attribution

| What | Provider |
|------|----------|
| Map data | © [OpenStreetMap](https://www.openstreetmap.org/copyright) contributors |
| Vector tiles | [OpenFreeMap](https://openfreemap.org/) ([OpenMapTiles](https://openmaptiles.org/) schema) |
| Place search | [Nominatim](https://nominatim.openstreetmap.org/) |

OpenStreetMap requires attribution wherever the map is shown. The source draws a small credit by default; if you turn
it off, credit "© OpenStreetMap contributors" elsewhere on your stream.

## Building

MapLibre Native is a git submodule, so clone recursively:

```sh
git clone --recursive https://github.com/Voidscape-Development/Cartographer.git
```

| Platform | Command | Notes |
|----------|---------|-------|
| Windows x64 | `cmake --preset windows-x64 && cmake --build --preset windows-x64` | Visual Studio 2022; dependencies are built by MapLibre's vendored vcpkg on first configure |
| macOS 14.3+ | `cmake --preset macos && cmake --build --preset macos` | Xcode 16; renders with Metal |
| Ubuntu 24.04 | `cmake --preset ubuntu-x86_64 && cmake --build --preset ubuntu-x86_64` | See `.github/scripts/utils.zsh/setup_ubuntu` for the required packages |

The first build compiles MapLibre Native and takes a while. The build system is the
[OBS plugin template](https://github.com/obsproject/obs-plugintemplate); its wiki documents the CI workflows.

## License

GPL-2.0-or-later, see [LICENSE](LICENSE). MapLibre Native is BSD-2-Clause licensed.
