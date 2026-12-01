# Event Horizon

An animated wallpaper for the [Singularity](https://sinty.dev/) desktop: a black hole bending the light of its accretion disk and the stars behind it.

![Event Horizon running as the desktop wallpaper on Singularity](docs/screenshot.png)

The disk turns slowly, faster toward the centre, and the camera drifts around it. Everything is drawn live on the GPU; there is no video file.

## What's in the repository

| Folder | What it is |
|---|---|
| `pack/` | The wallpaper itself: a manifest, four GLSL shaders and a still image. Plain text, nothing compiled. |
| `plugin/` | A Singularity shell plugin that runs a pack as the desktop wallpaper. |
| `ci/` | The script that builds the release archives. |

The plugin contains nothing specific to Event Horizon. It reads `pack/wallpaper.json`, compiles the shaders it lists on your GPU driver, and runs the passes in order.

## Requirements

- Singularity desktop (labwc compositor), with its development files: `singularity-1.0.pc` and the Vala bindings.
- A GPU with OpenGL 3.3 or OpenGL ES 3.0.
- To build: Meson, Vala, a C compiler, and the development packages for GTK 4, gtk4-layer-shell, libpeas 2, json-glib and libepoxy.

## Build and install

`plugin/build.sh` builds inside a container that already has the toolchain, against the Singularity installed on the host:

```bash
cd plugin
./build.sh install
```

It expects a podman image named `localhost/singularity-build:sid` and Singularity under `/opt/local`. Override either with the `IMAGE` and `SINGULARITY_PREFIX` environment variables.

`install` copies the plugin and the pack to `~/.local/share/singularity/plugins/event-horizon/`. It does not enable the plugin.

If the build dependencies are installed on the host, plain Meson works too:

```bash
cd plugin
PKG_CONFIG_PATH=/opt/local/lib/pkgconfig meson setup build
ninja -C build
```

## Enable it

Add `event-horizon` to the shell's enabled plugins, then restart the shell (or log out and back in). The shell only scans for new plugins when it starts.

```bash
gsettings get dev.sinty.desktop enabled-plugins
```

Take the list that prints, append `'event-horizon'`, and write it back with `gsettings set dev.sinty.desktop enabled-plugins "[...]"`. Removing it from the list turns the wallpaper off again.

## Settings

Open **Settings → Plugins → Event Horizon Wallpaper**. Changes apply live to every monitor and are saved to `~/.config/event-horizon/settings.ini`.

- **Palette**: Mono (default), Ember, Ion, Violet, Verdant.
- **Sliders**: tilt, roll, distance, position, disk size, brightness, bloom, Doppler, turbulence, stars, nebula and speed.
- **Pause on battery**: on by default.
- **Reset to defaults**: restores the look; it leaves the battery switch alone.

The controls are generated from the pack's manifest, so a different pack gets its own.

## When it pauses

While paused the wallpaper holds its last frame and the animation clock stops, so it resumes where it left off.

| Situation | Behaviour |
|---|---|
| Reduce motion is on, or GTK animations are off | Always paused |
| Power saver is on | Always paused |
| Running on battery | Paused, unless "Pause on battery" is switched off |
| An opaque window covers it | Nothing is drawn; the compositor stops asking for frames |

## Try it without the shell

The build also produces a standalone program that shows the same wallpaper windows from an ordinary process. Nothing is loaded into the shell.

```bash
LD_LIBRARY_PATH=/opt/local/lib plugin/build/event-horizon-wallpaper pack --settings
```

| Option | Effect |
|---|---|
| `PACK_DIR` | Folder holding `wallpaper.json`. Defaults to the installed pack. |
| `--settings` | Also open the controls in a window. |
| `--set ID=VALUE` | Change a saved parameter, for example `--set palette=ion`. |
| `--seconds N` | Quit after N seconds. |

Two environment variables help with testing: `EVENT_HORIZON_DEBUG=1` prints how many frames were actually drawn every two seconds, and `EVENT_HORIZON_FAKE_BATTERY=1` makes it behave as if on battery.

## Tests

Two parts are tested, and neither needs a GPU or a display:

- **The manifest parser.** It runs inside the shell, so it is tested against broken packs: wrong JSON types, missing pieces, shader paths that leave the pack folder. It also loads the pack in this repository and checks that every default sits inside its range.
- **The pause decision.** Every combination of reduced motion, power saver, battery and the "Pause on battery" switch.

```bash
cd plugin
./build.sh test
```

GitHub Actions runs the same tests on every pull request against `main` and on every push to it, on Debian 13 and Ubuntu 26.04. It builds the whole plugin, against a libsingularity built from source in the same job.

## Releases

Pushing a tag such as `v0.1.0` builds and tests the plugin on Debian 13 and Ubuntu 26.04 and, if both pass, publishes a GitHub release. The tag has to match the version in `plugin/meson.build`.

Each release carries:

| File | What it is |
|---|---|
| `event-horizon-VERSION-debian-trixie-x86_64.tar.gz` | The plugin, built on Debian 13. |
| `event-horizon-VERSION-ubuntu-resolute-x86_64.tar.gz` | The plugin, built on Ubuntu 26.04. |
| `event-horizon-pack-TAG.tar.gz` | The shader pack on its own. |

To install a prebuilt plugin, unpack it into your plugins folder, then [enable it](#enable-it):

```bash
mkdir -p ~/.local/share/singularity/plugins
```

```bash
tar -xzf event-horizon-*-x86_64.tar.gz -C ~/.local/share/singularity/plugins
```

Singularity has no stable plugin interface yet. Each archive has a `BUILD-INFO` file naming the libsingularity commit it was built against; if your Singularity is much newer or older and the plugin fails to load, build from source instead.

The builds come from `ci/build-release.sh`, which runs in a clean container and builds libsingularity from source first. You can run it yourself:

```bash
podman run --rm -v "$PWD:/work" -w /work debian:trixie ci/build-release.sh
```

## How it works

Each frame runs the passes listed in the manifest:

1. **Scene** (`scene.frag`). Each pixel fires a ray from the camera and steps it through space, bending it toward the hole the way gravity bends light. A ray that crosses the disk picks up its glow, a ray that falls in is black, and the rest sample the starfield in the direction they end up pointing. Rays that pass well clear of the disk skip the stepping and use a formula for the bend, which covers most of the screen.
2. **Bloom** (`bloom_down.frag`, `bloom_up.frag`). The bright parts are shrunk six times, each half the size of the last, then blended back up into a soft glow.
3. **Composite** (`composite.frag`). Scene and glow are added, tone-mapped so the disk keeps its colour, and dithered against banding.

The plugin opens one window per monitor on the compositor's background layer, above the shell's own wallpaper, and passes every click through to it. Frames are capped at the pack's rate (30 a second) and rendered at 75% scale. All monitors share one animation clock.

The scene is sized by the screen's height, or by its width on screens narrower than 16:9, so the disk always fits.

## The pack format

`wallpaper.json` (format 1) describes a wallpaper as data:

| Key | Meaning |
|---|---|
| `name`, `description` | Shown to the user. |
| `fps`, `scale` | Frame-rate cap and render scale. |
| `still` | A static image of the wallpaper. |
| `parameters` | Tunable values. A `float` has `min`, `max`, `step`, `default` and the `uniform` it drives (or `"builtin": "time_scale"`). A `choice` has `options`, each setting a group of uniforms. |
| `buffers` | Off-screen render targets: `id`, `scale` relative to the render size, and `format` (`rgba16f` or `rgba8`). |
| `passes` | Run in order. Each names a `shader`, a `target` (a buffer id or `"screen"`), its `inputs` (sampler name to buffer id), constant `uniforms`, and optionally `"blend": "add"`. |

Shaders are fragment shaders with no `#version` line; the host adds one. They declare `out vec4 fragColor` and can rely on two uniforms from the host: `uResolution` (the target's size in pixels) and `uTime` (seconds, scaled by the speed parameter).

## Limitations

- Singularity has no wallpaper hook for plugins yet, so this draws over the shell's wallpaper instead of replacing it. The panel, overview, lock screen and greeter still use whatever static wallpaper is set.
- Stacking above the shell's wallpaper has only been tested on labwc.
- Frame rate and render scale come from the pack and have no setting.
- The battery and power-saver pauses have not been exercised on real battery power.

## Licence

Event Horizon is free software, released under the [GNU General Public License, version 3](LICENSE). That covers the plugin and the pack, shaders and still image included.
