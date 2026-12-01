//! packview: a native viewer for shader-pack wallpapers.
//!
//! It is a small reference host. It reads `wallpaper.json`, compiles the
//! listed fragment shaders on this machine's GPU driver, allocates the
//! buffers and runs the passes in order, feeding them `uResolution`, `uTime`
//! and the manifest's parameters. Nothing about any wallpaper's look lives here.

mod pack;
mod render;

use std::num::NonZeroU32;
use std::path::PathBuf;
use std::time::{Duration, Instant};

use glutin::config::{ConfigTemplateBuilder, GlConfig};
use glutin::context::{ContextApi, ContextAttributesBuilder, NotCurrentGlContext, PossiblyCurrentContext, Version};
use glutin::display::{GetGlDisplay, GlDisplay};
use glutin::surface::{GlSurface, Surface, SwapInterval, WindowSurface};
use glutin_winit::{DisplayBuilder, GlWindow};
use raw_window_handle::HasWindowHandle;
use winit::application::ApplicationHandler;
use winit::dpi::LogicalSize;
use winit::event::{ElementState, KeyEvent, WindowEvent};
use winit::event_loop::{ActiveEventLoop, ControlFlow, EventLoop};
use winit::keyboard::{Key, NamedKey};
use winit::window::{Fullscreen, Window, WindowId};

use pack::Pack;
use render::Renderer;

const USAGE: &str = "\
packview [PACK_DIR] [options]

  PACK_DIR             folder holding wallpaper.json (default: pack)
  --set ID=VALUE       override a parameter, e.g. --set nebula=1 --set palette=ion
  --fps N              frame-rate cap (default: the pack's)
  --scale X            render scale, 0.1 to 1 (default: the pack's)
  --fullscreen         start fullscreen
  --still OUT.png      render one frame to a PNG and exit
  --bench              time 200 frames off screen, print the average, and exit
  --size WxH           exact render size for --still / --bench, ignoring
                       --scale (default 3840x2160)
  --time T             animation time for --still, in seconds (default 20)

Keys: Space pause · F fullscreen · 1-9 pick a palette option · Esc quit";

struct Options {
    pack_dir: PathBuf,
    sets: Vec<(String, String)>,
    fps: Option<f64>,
    scale: Option<f64>,
    fullscreen: bool,
    still: Option<PathBuf>,
    bench: bool,
    size: (i32, i32),
    time: f32,
}

fn parse_args() -> Result<Options, String> {
    let mut o = Options {
        pack_dir: PathBuf::from("pack"), sets: vec![], fps: None, scale: None, fullscreen: false,
        still: None, bench: false, size: (3840, 2160), time: 20.0,
    };
    let mut args = std::env::args().skip(1);
    while let Some(a) = args.next() {
        let mut value = |name: &str| args.next().ok_or(format!("{name} needs a value"));
        match a.as_str() {
            "-h" | "--help" => return Err(String::new()),
            "--set" => {
                let v = value("--set")?;
                let (k, v) = v.split_once('=').ok_or("--set takes ID=VALUE")?;
                o.sets.push((k.to_string(), v.to_string()));
            }
            "--fps" => o.fps = Some(value("--fps")?.parse().map_err(|_| "--fps takes a number")?),
            "--scale" => o.scale = Some(value("--scale")?.parse().map_err(|_| "--scale takes a number")?),
            "--time" => o.time = value("--time")?.parse().map_err(|_| "--time takes a number")?,
            "--fullscreen" => o.fullscreen = true,
            "--bench" => o.bench = true,
            "--still" => o.still = Some(PathBuf::from(value("--still")?)),
            "--size" => {
                let v = value("--size")?;
                let (w, h) = v.split_once('x').ok_or("--size takes WxH")?;
                o.size = (w.parse().map_err(|_| "--size takes WxH")?, h.parse().map_err(|_| "--size takes WxH")?);
            }
            s if s.starts_with('-') => return Err(format!("unknown option {s}")),
            s => o.pack_dir = PathBuf::from(s),
        }
    }
    Ok(o)
}

struct Gfx {
    window: Window,
    surface: Surface<WindowSurface>,
    context: PossiblyCurrentContext,
    renderer: Renderer,
}

struct App {
    opts: Options,
    pack: Option<Pack>,
    gfx: Option<Gfx>,
    error: Option<String>,
    paused: bool,
    sim_time: f64,
    last: Instant,
    next_frame: Instant,
    frames: u32,
    fps_since: Instant,
}

impl App {
    fn start(&mut self, event_loop: &ActiveEventLoop) -> Result<(), String> {
        let pack = self.pack.take().expect("pack loaded");
        let offscreen = self.opts.still.is_some() || self.opts.bench;
        let mut attrs = Window::default_attributes()
            .with_title(format!("{} — packview", pack.manifest.name))
            .with_inner_size(LogicalSize::new(1280.0, 720.0));
        if self.opts.fullscreen && !offscreen {
            attrs = attrs.with_fullscreen(Some(Fullscreen::Borderless(None)));
        }

        let (window, config) = DisplayBuilder::new()
            .with_window_attributes(Some(attrs))
            .build(event_loop, ConfigTemplateBuilder::new(), |configs| {
                // no multisampling: every pass is a full-screen triangle
                configs.reduce(|a, b| if b.num_samples() < a.num_samples() { b } else { a }).unwrap()
            })
            .map_err(|e| format!("could not create a GL display: {e}"))?;
        let window = window.ok_or("could not create a window")?;
        let raw = window.window_handle().map_err(|e| e.to_string())?.as_raw();
        let display = config.display();

        // Desktop GL 3.3 core first, then GLES 3.0; the pack's GLSL runs on both.
        let apis = [ContextApi::OpenGl(Some(Version::new(3, 3))), ContextApi::Gles(Some(Version::new(3, 0)))];
        let not_current = apis.iter().find_map(|api| {
            let attrs = ContextAttributesBuilder::new().with_context_api(*api).build(Some(raw));
            unsafe { display.create_context(&config, &attrs).ok() }
        }).ok_or("this GPU driver offers neither OpenGL 3.3 nor OpenGL ES 3.0")?;

        let surface_attrs = window.build_surface_attributes(Default::default()).map_err(|e| e.to_string())?;
        let surface = unsafe { display.create_window_surface(&config, &surface_attrs) }.map_err(|e| e.to_string())?;
        let context = not_current.make_current(&surface).map_err(|e| e.to_string())?;
        let gl = unsafe { glow::Context::from_loader_function_cstr(|s| display.get_proc_address(s)) };

        let scale = self.opts.scale.or(pack.manifest.scale).unwrap_or(1.0).clamp(0.1, 1.0);
        let mut renderer = Renderer::new(gl, pack, scale)?;
        for (id, value) in &self.opts.sets {
            renderer.set(id, value)?;
        }

        if offscreen {
            let (w, h) = self.opts.size;
            if let Some(path) = &self.opts.still {
                let pixels = renderer.render_offscreen(w, h, self.opts.time, 1);
                write_png(path, w as u32, h as u32, &pixels)?;
                println!("wrote {} ({w}x{h}, t={}s)", path.display(), self.opts.time);
            } else {
                renderer.render_offscreen(w, h, 0.0, 20);   // warm up: shader caches, clocks
                let t = Instant::now();
                renderer.render_offscreen(w, h, 0.0, 200);
                let ms = t.elapsed().as_secs_f64() * 1000.0 / 200.0;
                println!("{w}x{h}, full resolution: {ms:.2} ms per frame ({})", renderer.gpu_name());
            }
            event_loop.exit();
            return Ok(());
        }

        let _ = surface.set_swap_interval(&context, SwapInterval::Wait(NonZeroU32::new(1).unwrap()));
        let size = window.inner_size();
        renderer.resize(size.width as i32, size.height as i32);
        println!("{}: {} · {}", renderer.name(), renderer.gpu_name(), USAGE.lines().last().unwrap());
        self.gfx = Some(Gfx { window, surface, context, renderer });
        self.last = Instant::now();
        self.next_frame = self.last;
        self.fps_since = self.last;
        Ok(())
    }

    fn fps_cap(&self) -> f64 {
        let pack_fps = self.gfx.as_ref().and_then(|g| g.renderer.fps());
        self.opts.fps.or(pack_fps).unwrap_or(30.0).clamp(1.0, 240.0)
    }
}

impl ApplicationHandler for App {
    fn resumed(&mut self, event_loop: &ActiveEventLoop) {
        if self.gfx.is_some() || self.pack.is_none() {
            return;
        }
        if let Err(e) = self.start(event_loop) {
            self.error = Some(e);
            event_loop.exit();
        }
    }

    fn window_event(&mut self, event_loop: &ActiveEventLoop, _id: WindowId, event: WindowEvent) {
        let Some(gfx) = self.gfx.as_mut() else { return };
        match event {
            WindowEvent::CloseRequested => event_loop.exit(),
            WindowEvent::Resized(size) => {
                if let (Some(w), Some(h)) = (NonZeroU32::new(size.width), NonZeroU32::new(size.height)) {
                    gfx.surface.resize(&gfx.context, w, h);
                    gfx.renderer.resize(size.width as i32, size.height as i32);
                    gfx.window.request_redraw();
                }
            }
            WindowEvent::KeyboardInput { event: KeyEvent { logical_key, state: ElementState::Pressed, repeat: false, .. }, .. } => {
                match logical_key.as_ref() {
                    Key::Named(NamedKey::Escape) => event_loop.exit(),
                    Key::Named(NamedKey::Space) => self.paused = !self.paused,
                    Key::Character("f") | Key::Character("F") => {
                        let on = gfx.window.fullscreen().is_some();
                        gfx.window.set_fullscreen(if on { None } else { Some(Fullscreen::Borderless(None)) });
                    }
                    Key::Character(c) => {
                        if let Some(n) = c.chars().next().and_then(|c| c.to_digit(10)).filter(|n| *n >= 1) {
                            gfx.renderer.pick_choice(n as usize - 1);
                        }
                    }
                    _ => {}
                }
            }
            WindowEvent::RedrawRequested => {
                let now = Instant::now();
                let dt = (now - self.last).as_secs_f64().min(0.1);
                self.last = now;
                if !self.paused {
                    self.sim_time += dt * gfx.renderer.time_scale();
                }
                gfx.renderer.render_to_screen(self.sim_time as f32);
                let _ = gfx.surface.swap_buffers(&gfx.context);

                self.frames += 1;
                if now - self.fps_since >= Duration::from_secs(1) {
                    let (w, h) = gfx.renderer.render_size();
                    gfx.window.set_title(&format!("{} — {} fps · {w}×{h}", gfx.renderer.name(), self.frames));
                    self.frames = 0;
                    self.fps_since = now;
                }
            }
            _ => {}
        }
    }

    fn about_to_wait(&mut self, event_loop: &ActiveEventLoop) {
        let interval = Duration::from_secs_f64(1.0 / self.fps_cap());
        let Some(gfx) = self.gfx.as_ref() else { return };
        let now = Instant::now();
        if now >= self.next_frame {
            gfx.window.request_redraw();
            self.next_frame = (self.next_frame + interval).max(now);
        }
        event_loop.set_control_flow(ControlFlow::WaitUntil(self.next_frame));
    }
}

fn write_png(path: &std::path::Path, w: u32, h: u32, rgba: &[u8]) -> Result<(), String> {
    let file = std::fs::File::create(path).map_err(|e| format!("{}: {e}", path.display()))?;
    let mut enc = png::Encoder::new(std::io::BufWriter::new(file), w, h);
    enc.set_color(png::ColorType::Rgb);
    enc.set_depth(png::BitDepth::Eight);
    let mut writer = enc.write_header().map_err(|e| e.to_string())?;
    // GL rows run bottom-up; PNG rows run top-down. Drop alpha on the way.
    let mut rgb = Vec::with_capacity((w * h * 3) as usize);
    for row in rgba.chunks_exact((w * 4) as usize).rev() {
        for px in row.chunks_exact(4) {
            rgb.extend_from_slice(&px[..3]);
        }
    }
    writer.write_image_data(&rgb).map_err(|e| e.to_string())
}

fn main() {
    let opts = match parse_args() {
        Ok(o) => o,
        Err(e) => {
            if !e.is_empty() { eprintln!("packview: {e}\n"); }
            eprintln!("{USAGE}");
            std::process::exit(if e.is_empty() { 0 } else { 2 });
        }
    };
    let pack = match Pack::load(&opts.pack_dir) {
        Ok(p) => p,
        Err(e) => { eprintln!("packview: {e}"); std::process::exit(1); }
    };
    let event_loop = EventLoop::new().expect("event loop");
    let now = Instant::now();
    let mut app = App {
        opts, pack: Some(pack), gfx: None, error: None, paused: false, sim_time: 0.0,
        last: now, next_frame: now, frames: 0, fps_since: now,
    };
    event_loop.run_app(&mut app).expect("event loop");
    if let Some(e) = app.error {
        eprintln!("packview: {e}");
        std::process::exit(1);
    }
}
