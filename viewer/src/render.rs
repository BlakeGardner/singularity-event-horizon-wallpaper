//! Runs a pack's passes with OpenGL.

use std::collections::HashMap;

use glow::HasContext;

use crate::pack::{Pack, UniformValue};

/// The host supplies the vertex stage: one triangle that covers the target.
const VERTEX: &str = "
void main(){
  vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
  gl_Position = vec4(p * 2. - 1., 0., 1.);
}";

struct Program {
    id: glow::Program,
    locations: HashMap<String, glow::UniformLocation>,
}

struct Target {
    texture: glow::Texture,
    framebuffer: glow::Framebuffer,
    w: i32,
    h: i32,
}

enum Value {
    Float(f32),
    Choice(usize),
}

pub struct Renderer {
    gl: glow::Context,
    pack: Pack,
    programs: HashMap<String, Program>,
    buffers: HashMap<String, Target>,
    values: Vec<Value>,           // one per manifest parameter, same order
    scale: f64,
    screen: (i32, i32),
    render: (i32, i32),
}

impl Renderer {
    pub fn new(gl: glow::Context, pack: Pack, scale: f64) -> Result<Renderer, String> {
        // The pack's GLSL carries no #version line; pick the one this context speaks.
        let header = if gl.version().is_embedded {
            "#version 300 es\nprecision highp float;\nprecision highp sampler2D;\n#line 1\n"
        } else {
            "#version 330 core\n#line 1\n"
        };

        // Every uniform name the manifest can drive, looked up once per program.
        let m = &pack.manifest;
        let mut names: Vec<&str> = vec!["uResolution", "uTime"];
        for p in &m.parameters {
            names.extend(p.uniform.as_deref());
            names.extend(p.options.iter().flat_map(|o| o.uniforms.keys().map(String::as_str)));
        }
        for pass in &m.passes {
            names.extend(pass.uniforms.keys().map(String::as_str));
            names.extend(pass.inputs.keys().map(String::as_str));
        }

        let mut programs = HashMap::new();
        unsafe {
            let vao = gl.create_vertex_array()?;
            gl.bind_vertex_array(Some(vao));   // core profile needs one bound, even with no attributes
            for (path, source) in &pack.sources {
                let id = gl.create_program()?;
                for (kind, text, label) in [
                    (glow::VERTEX_SHADER, format!("{header}{VERTEX}"), "host vertex shader"),
                    (glow::FRAGMENT_SHADER, format!("{header}{source}"), path.as_str()),
                ] {
                    let shader = gl.create_shader(kind)?;
                    gl.shader_source(shader, &text);
                    gl.compile_shader(shader);
                    if !gl.get_shader_compile_status(shader) {
                        return Err(format!("{label}:\n{}", gl.get_shader_info_log(shader)));
                    }
                    gl.attach_shader(id, shader);
                }
                gl.link_program(id);
                if !gl.get_program_link_status(id) {
                    return Err(format!("{path}:\n{}", gl.get_program_info_log(id)));
                }
                let locations = names.iter()
                    .filter_map(|n| gl.get_uniform_location(id, n).map(|l| (n.to_string(), l)))
                    .collect();
                programs.insert(path.clone(), Program { id, locations });
            }
        }

        let values = m.parameters.iter().map(|p| match p.kind.as_str() {
            "choice" => Value::Choice(p.options.iter().position(|o| Some(o.id.as_str()) == p.default.as_str()).unwrap_or(0)),
            _ => Value::Float(p.default.as_f64().unwrap_or(0.0) as f32),
        }).collect();

        Ok(Renderer { gl, pack, programs, buffers: HashMap::new(), values, scale, screen: (0, 0), render: (0, 0) })
    }

    pub fn name(&self) -> &str { &self.pack.manifest.name }
    pub fn fps(&self) -> Option<f64> { self.pack.manifest.fps }
    pub fn render_size(&self) -> (i32, i32) { self.render }
    pub fn gpu_name(&self) -> String { unsafe { self.gl.get_parameter_string(glow::RENDERER) } }

    /// Set a parameter from text, as `--set id=value` does.
    pub fn set(&mut self, id: &str, text: &str) -> Result<(), String> {
        let params = &self.pack.manifest.parameters;
        let i = params.iter().position(|p| p.id == id).ok_or_else(|| {
            format!("no parameter \"{id}\" (have: {})", params.iter().map(|p| p.id.as_str()).collect::<Vec<_>>().join(", "))
        })?;
        let p = &params[i];
        self.values[i] = if p.kind == "choice" {
            Value::Choice(p.options.iter().position(|o| o.id == text).ok_or_else(|| {
                format!("\"{id}\" has no option \"{text}\" (have: {})", p.options.iter().map(|o| o.id.as_str()).collect::<Vec<_>>().join(", "))
            })?)
        } else {
            let v: f32 = text.parse().map_err(|_| format!("\"{id}\" takes a number"))?;
            Value::Float(v.clamp(p.min.unwrap_or(f32::MIN), p.max.unwrap_or(f32::MAX)))
        };
        Ok(())
    }

    /// Pick option `n` of the first choice parameter (the number keys).
    pub fn pick_choice(&mut self, n: usize) {
        let params = &self.pack.manifest.parameters;
        if let Some(i) = params.iter().position(|p| p.kind == "choice") {
            if n < params[i].options.len() {
                self.values[i] = Value::Choice(n);
            }
        }
    }

    pub fn time_scale(&self) -> f64 {
        let params = &self.pack.manifest.parameters;
        params.iter().zip(&self.values).find_map(|(p, v)| match v {
            Value::Float(f) if p.builtin.as_deref() == Some("time_scale") => Some(*f as f64),
            _ => None,
        }).unwrap_or(1.0)
    }

    /// The window changed size: re-allocate the buffers at the render resolution.
    pub fn resize(&mut self, w: i32, h: i32) {
        self.screen = (w.max(1), h.max(1));
        let rw = ((w as f64 * self.scale).round() as i32).max(2);
        let rh = ((h as f64 * self.scale).round() as i32).max(2);
        self.allocate(rw, rh);
    }

    fn allocate(&mut self, w: i32, h: i32) {
        if self.render == (w, h) && !self.buffers.is_empty() {
            return;
        }
        self.render = (w, h);
        let gl = &self.gl;
        unsafe {
            for (_, old) in self.buffers.drain() {
                gl.delete_texture(old.texture);
                gl.delete_framebuffer(old.framebuffer);
            }
            for spec in &self.pack.manifest.buffers {
                let float = spec.format.as_deref() == Some("rgba16f");
                let bw = ((w as f64 * spec.scale).round() as i32).max(2);
                let bh = ((h as f64 * spec.scale).round() as i32).max(2);
                self.buffers.insert(spec.id.clone(), make_target(gl, bw, bh, float));
            }
        }
    }

    pub fn render_to_screen(&self, time: f32) {
        self.run_passes(time, None, self.screen);
    }

    /// Render `frames` frames at an exact size, off screen, and return the last
    /// one as bottom-up RGBA bytes. Waits for the GPU, so it can be timed.
    pub fn render_offscreen(&mut self, w: i32, h: i32, time: f32, frames: u32) -> Vec<u8> {
        self.allocate(w, h);
        let out = unsafe { make_target(&self.gl, w, h, false) };
        let mut pixels = vec![0u8; (w * h * 4) as usize];
        for _ in 0..frames {
            self.run_passes(time, Some(out.framebuffer), (w, h));
            unsafe { self.gl.finish() };
        }
        unsafe {
            let gl = &self.gl;
            gl.bind_framebuffer(glow::FRAMEBUFFER, Some(out.framebuffer));
            gl.read_pixels(0, 0, w, h, glow::RGBA, glow::UNSIGNED_BYTE, glow::PixelPackData::Slice(Some(&mut pixels)));
            gl.delete_texture(out.texture);
            gl.delete_framebuffer(out.framebuffer);
        }
        pixels
    }

    fn run_passes(&self, time: f32, screen: Option<glow::Framebuffer>, screen_size: (i32, i32)) {
        let gl = &self.gl;
        let m = &self.pack.manifest;
        unsafe {
            for pass in &m.passes {
                let program = &self.programs[&pass.shader];
                let (framebuffer, w, h) = match self.buffers.get(&pass.target) {
                    Some(t) => (Some(t.framebuffer), t.w, t.h),
                    None => (screen, screen_size.0, screen_size.1),
                };
                gl.bind_framebuffer(glow::FRAMEBUFFER, framebuffer);
                gl.viewport(0, 0, w, h);
                gl.use_program(Some(program.id));

                let loc = |name: &str| program.locations.get(name);
                gl.uniform_2_f32(loc("uResolution"), w as f32, h as f32);
                gl.uniform_1_f32(loc("uTime"), time);
                for (p, value) in m.parameters.iter().zip(&self.values) {
                    match value {
                        Value::Float(v) => if let Some(name) = &p.uniform { gl.uniform_1_f32(loc(name), *v) },
                        Value::Choice(i) => for (name, v) in &p.options[*i].uniforms { set_uniform(gl, loc(name), v) },
                    }
                }
                for (name, v) in &pass.uniforms {
                    set_uniform(gl, loc(name), v);
                }
                for (unit, (name, buffer)) in pass.inputs.iter().enumerate() {
                    gl.active_texture(glow::TEXTURE0 + unit as u32);
                    gl.bind_texture(glow::TEXTURE_2D, Some(self.buffers[buffer].texture));
                    gl.uniform_1_i32(loc(name), unit as i32);
                }
                if pass.blend.as_deref() == Some("add") {
                    gl.enable(glow::BLEND);
                    gl.blend_func(glow::ONE, glow::ONE);
                } else {
                    gl.disable(glow::BLEND);
                }
                gl.draw_arrays(glow::TRIANGLES, 0, 3);
            }
        }
    }
}

unsafe fn set_uniform(gl: &glow::Context, loc: Option<&glow::UniformLocation>, value: &UniformValue) {
    match value {
        UniformValue::Scalar(v) => gl.uniform_1_f32(loc, *v),
        UniformValue::Vector(v) => match v.len() {
            2 => gl.uniform_2_f32_slice(loc, v),
            3 => gl.uniform_3_f32_slice(loc, v),
            4 => gl.uniform_4_f32_slice(loc, v),
            _ => {}
        },
    }
}

unsafe fn make_target(gl: &glow::Context, w: i32, h: i32, float: bool) -> Target {
    let texture = gl.create_texture().expect("texture");
    gl.bind_texture(glow::TEXTURE_2D, Some(texture));
    let (internal, kind) = if float { (glow::RGBA16F, glow::HALF_FLOAT) } else { (glow::RGBA8, glow::UNSIGNED_BYTE) };
    gl.tex_image_2d(glow::TEXTURE_2D, 0, internal as i32, w, h, 0, glow::RGBA, kind, glow::PixelUnpackData::Slice(None));
    for (name, value) in [
        (glow::TEXTURE_MIN_FILTER, glow::LINEAR), (glow::TEXTURE_MAG_FILTER, glow::LINEAR),
        (glow::TEXTURE_WRAP_S, glow::CLAMP_TO_EDGE), (glow::TEXTURE_WRAP_T, glow::CLAMP_TO_EDGE),
    ] {
        gl.tex_parameter_i32(glow::TEXTURE_2D, name, value as i32);
    }
    let framebuffer = gl.create_framebuffer().expect("framebuffer");
    gl.bind_framebuffer(glow::FRAMEBUFFER, Some(framebuffer));
    gl.framebuffer_texture_2d(glow::FRAMEBUFFER, glow::COLOR_ATTACHMENT0, glow::TEXTURE_2D, Some(texture), 0);
    Target { texture, framebuffer, w, h }
}
