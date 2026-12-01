//! The on-disk pack: `wallpaper.json` plus the shader sources it names.

use std::collections::BTreeMap;
use std::path::Path;

use serde::Deserialize;

#[derive(Deserialize)]
pub struct Manifest {
    pub format: u32,
    pub name: String,
    pub fps: Option<f64>,
    pub scale: Option<f64>,
    #[serde(default)]
    pub parameters: Vec<Parameter>,
    pub buffers: Vec<BufferSpec>,
    pub passes: Vec<Pass>,
}

#[derive(Deserialize)]
pub struct Parameter {
    pub id: String,
    #[serde(rename = "type")]
    pub kind: String,                 // "float" or "choice"
    pub default: serde_json::Value,
    pub min: Option<f32>,
    pub max: Option<f32>,
    pub uniform: Option<String>,      // float: the uniform it drives
    pub builtin: Option<String>,      // float: a host value it drives instead ("time_scale")
    #[serde(default)]
    pub options: Vec<Choice>,         // choice: each option sets a group of uniforms
}

#[derive(Deserialize)]
pub struct Choice {
    pub id: String,
    #[serde(default)]
    pub uniforms: BTreeMap<String, UniformValue>,
}

#[derive(Deserialize, Clone)]
#[serde(untagged)]
pub enum UniformValue {
    Scalar(f32),
    Vector(Vec<f32>),
}

#[derive(Deserialize)]
pub struct BufferSpec {
    pub id: String,
    pub scale: f64,                   // relative to the render resolution
    pub format: Option<String>,       // "rgba16f" or "rgba8" (default)
}

#[derive(Deserialize)]
pub struct Pass {
    pub shader: String,
    pub target: String,               // a buffer id, or "screen"
    #[serde(default)]
    pub inputs: BTreeMap<String, String>,          // sampler uniform -> buffer id
    #[serde(default)]
    pub uniforms: BTreeMap<String, UniformValue>,  // constants for this pass
    pub blend: Option<String>,        // "add", or absent to overwrite
}

pub struct Pack {
    pub manifest: Manifest,
    pub sources: BTreeMap<String, String>,   // shader path -> GLSL, without a #version line
}

impl Pack {
    pub fn load(dir: &Path) -> Result<Pack, String> {
        let path = dir.join("wallpaper.json");
        let text = std::fs::read_to_string(&path).map_err(|e| format!("{}: {e}", path.display()))?;
        let manifest: Manifest = serde_json::from_str(&text).map_err(|e| format!("{}: {e}", path.display()))?;
        if manifest.format != 1 {
            return Err(format!("{}: unsupported pack format {}", path.display(), manifest.format));
        }

        // Check every reference up front so a bad pack fails with a clear message.
        let known = |id: &str| manifest.buffers.iter().any(|b| b.id == id);
        if !manifest.passes.iter().any(|p| p.target == "screen") {
            return Err("the pack has no pass that targets \"screen\"".into());
        }
        let mut sources = BTreeMap::new();
        for (i, pass) in manifest.passes.iter().enumerate() {
            if pass.target != "screen" && !known(&pass.target) {
                return Err(format!("pass {i}: unknown target buffer \"{}\"", pass.target));
            }
            for id in pass.inputs.values() {
                if !known(id) {
                    return Err(format!("pass {i}: unknown input buffer \"{id}\""));
                }
                if *id == pass.target {
                    return Err(format!("pass {i}: reads and writes buffer \"{id}\" at once"));
                }
            }
            if !sources.contains_key(&pass.shader) {
                // shader paths stay inside the pack folder
                let rel = Path::new(&pass.shader);
                if rel.is_absolute() || rel.components().any(|c| !matches!(c, std::path::Component::Normal(_))) {
                    return Err(format!("pass {i}: shader path \"{}\" must stay inside the pack", pass.shader));
                }
                let file = dir.join(rel);
                let src = std::fs::read_to_string(&file).map_err(|e| format!("{}: {e}", file.display()))?;
                sources.insert(pass.shader.clone(), src);
            }
        }
        for p in &manifest.parameters {
            match p.kind.as_str() {
                "float" if p.default.is_number() => {}
                "choice" if p.options.iter().any(|o| Some(o.id.as_str()) == p.default.as_str()) => {}
                "float" | "choice" => return Err(format!("parameter \"{}\": bad default", p.id)),
                other => return Err(format!("parameter \"{}\": unknown type \"{other}\"", p.id)),
            }
        }
        Ok(Pack { manifest, sources })
    }
}
