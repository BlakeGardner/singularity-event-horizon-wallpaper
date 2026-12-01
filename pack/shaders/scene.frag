// Event Horizon: lensed black hole, accretion disk and starfield.
// Writes linear HDR colour; bloom and tone mapping happen in later passes.

uniform vec2  uResolution;   // size of this pass's target, in pixels
uniform float uTime;      // seconds, already scaled by the Speed parameter
uniform float uTilt;      // camera elevation above the disk plane, degrees
uniform float uRoll;      // screen roll, degrees
uniform float uDist;      // camera distance, in horizon radii
uniform float uOffsetX, uOffsetY;   // where the hole sits on screen (-1..1)
uniform float uDiskOut;   // outer disk radius
uniform float uBright;
uniform float uDoppler;   // 0 = symmetric disk, 1 = physically lopsided
uniform float uStars;
uniform float uNebula;
uniform float uDetail;    // disk turbulence
uniform vec3  uHot;
uniform vec3  uCool;

out vec4 fragColor;

const float R_IN  = 2.6;  // inner disk edge (horizon radius = 1)
const int   STEPS = 140;

// ---------- hashing / noise ----------
float hash11(float p){ p = fract(p * .1031); p *= p + 33.33; p *= p + p; return fract(p); }
float hash21(vec2 p){ vec3 p3 = fract(vec3(p.xyx) * .1031); p3 += dot(p3, p3.yzx + 33.33); return fract((p3.x + p3.y) * p3.z); }
float hash31(vec3 p){ p = fract(p * .1031); p += dot(p, p.zyx + 31.32); return fract((p.x + p.y) * p.z); }
vec3  hash33(vec3 p){ p = fract(p * vec3(.1031, .1030, .0973)); p += dot(p, p.yxz + 33.33); return fract((p.xxy + p.yxx) * p.zyx); }

float noise2(vec2 p){
  vec2 i = floor(p), f = fract(p); f = f*f*(3.-2.*f);
  return mix(mix(hash21(i), hash21(i+vec2(1,0)), f.x),
             mix(hash21(i+vec2(0,1)), hash21(i+vec2(1,1)), f.x), f.y);
}
float noise3(vec3 p){
  vec3 i = floor(p), f = fract(p); f = f*f*(3.-2.*f);
  return mix(mix(mix(hash31(i),             hash31(i+vec3(1,0,0)), f.x),
                 mix(hash31(i+vec3(0,1,0)), hash31(i+vec3(1,1,0)), f.x), f.y),
             mix(mix(hash31(i+vec3(0,0,1)), hash31(i+vec3(1,0,1)), f.x),
                 mix(hash31(i+vec3(0,1,1)), hash31(i+vec3(1,1,1)), f.x), f.y), f.z);
}
float fbm2(vec2 p){ float a = .5, s = 0.; for (int i = 0; i < 4; i++){ s += a*noise2(p); p = p*2.03 + 7.1; a *= .5; } return s; }
float fbm3(vec3 p){ float a = .5, s = 0.; for (int i = 0; i < 4; i++){ s += a*noise3(p); p = p*2.02 + 3.7; a *= .5; } return s; }

// ---------- background sky, sampled by the *bent* ray direction ----------
vec3 sky(vec3 d){
  vec3 c = vec3(0.);
  for (int i = 0; i < 3; i++){
    float fi = float(i);
    vec3 p  = d * (38. + fi*52.);
    vec3 id = floor(p), f = fract(p) - .5;
    vec3 h  = hash33(id + fi*17.3);
    float pick = hash31(id + 91.7 + fi);
    float dd = length(f - (h - .5)*.7);
    float m  = smoothstep(.11, 0., dd); m *= m;
    float tw = .8 + .2*sin(uTime*(1. + h.y*2.5) + h.z*6.283);
    vec3 tint = mix(vec3(1., .82, .66), vec3(.7, .82, 1.), h.x);
    c += step(1. - .32*uStars, pick) * m * tw * tint * (.35 + 2.2*pow(h.z, 5.));
  }
  // faint galactic band + dust
  vec3 n = normalize(vec3(.35, 1., .25));
  float band = exp(-pow(dot(d, n)*2.6, 2.));
  float dust = fbm3(d*2.3 + 4.);
  float neb  = fbm3(d*1.1 - 2.);
  c += uNebula * (band*(.25 + dust*dust*1.6)*mix(uCool, vec3(.55,.6,.8), .6)*.05
               +  pow(neb, 3.)*uCool*.05);
  return c;
}

// ---------- accretion disk emission at a point in the disk plane ----------
vec4 disk(vec3 hit, vec3 rayDir){
  float r = length(hit.xz);
  if (r < R_IN || r > uDiskOut) return vec4(0.);

  // Differential (Keplerian) rotation. Two phases, each always pre-wound,
  // cross-faded so the shear never accumulates without bound.
  float om = 2.2 * pow(r, -1.5);
  const float T = 14.;
  float ph = mod(uTime, T) / T;
  float ta = T*(1. + ph), tb = T*(1. + fract(ph + .5));
  float wa = 1. - abs(2.*ph - 1.);
  float ca = cos(om*ta), sa = sin(om*ta), cb = cos(om*tb), sb = sin(om*tb);
  vec2 qa = mat2(ca, -sa, sa, ca) * hit.xz;
  vec2 qb = mat2(cb, -sb, sb, cb) * hit.xz;
  float tex = mix(fbm2(qb*1.25 + 31.), fbm2(qa*1.25), wa);
  float rings = .6 + .4*noise2(vec2(r*2.2, 2.));
  float dens = mix(1., smoothstep(.18, .78, tex)*1.7, uDetail) * mix(1., rings, uDetail*.8);

  float temp = pow(R_IN / r, .75);
  float edge = smoothstep(R_IN, R_IN + .5, r) * smoothstep(uDiskOut, uDiskOut*.55, r);

  // relativistic beaming: the side rotating toward the camera is brighter and hotter
  vec3  vel = vec3(-hit.z, 0., hit.x) / r * sqrt(.5 / r);
  float D   = 1. / (1. - dot(vel, -rayDir));
  float beam = mix(1., D*D*D, uDoppler);
  temp *= mix(1., D, uDoppler*.6);
  float grav = sqrt(max(1. - 1./r, 0.));

  vec3 col = mix(uCool, uHot, clamp(temp, 0., 1.));
  col += vec3(1., .9, .8) * pow(clamp(temp, 0., 1.2), 6.) * .25;   // white-hot inner edge
  float I = temp*temp * dens * edge * beam * grav * uBright * 1.7;
  return vec4(col * I, clamp(dens*edge*.9, 0., 1.));
}

void main(){
  // Size the scene by the height, or by the width on screens narrower than
  // 16:9, so the disk shrinks to fit instead of running off the sides.
  float fit = min(uResolution.y, uResolution.x * 9. / 16.);
  vec2 uv = (gl_FragCoord.xy*2. - uResolution) / fit;
  uv -= vec2(uOffsetX, uOffsetY) * uResolution / fit;
  float roll = radians(uRoll), cr = cos(roll), sr = sin(roll);
  uv = mat2(cr, -sr, sr, cr) * uv;

  // camera: slow orbit, gentle breathing of the tilt
  float az   = uTime * .012;
  float tilt = radians(uTilt) + .012*sin(uTime*.07);
  vec3 ro  = uDist * vec3(sin(az)*cos(tilt), sin(tilt), cos(az)*cos(tilt));
  vec3 fw  = normalize(-ro);
  vec3 rt  = normalize(cross(fw, vec3(0., 1., 0.)));
  vec3 up  = cross(rt, fw);
  vec3 v   = normalize(fw*1.9 + rt*uv.x + up*uv.y);

  // photon path in Schwarzschild geometry: a = -1.5 h^2 p / r^5
  vec3  p  = ro;
  vec3  hv = cross(p, v);
  float h2 = dot(hv, hv);
  vec3  col = vec3(0.);
  float trans = 1.;
  float glow = 0.;
  bool  captured = false;
  float farR = max(uDist, uDiskOut) + 2.;

  // Rays whose impact parameter clears the disk can't hit anything: skip the
  // march and bend them analytically (weak-field deflection, 2nd order).
  vec3  toH  = -ro;
  float tca  = dot(toH, v);
  vec3  perp = toH - v*tca;
  float b    = length(perp);
  bool  farRay = b > uDiskOut + 1.5;
  if (farRay){
    // same haze integral the march accumulates (dt / r^4), in closed form, so the
    // glow carries on smoothly past the cutoff instead of stopping on a circle
    float b2 = b*b, tEnd = sqrt(max(farR*farR - b2, 0.));
    glow = (tEnd/(b2 + tEnd*tEnd) + tca/(b2 + tca*tca)) / (2.*b2)
         + (atan(tEnd/b) + atan(tca/b)) / (2.*b2*b);
    float a = (1. + tca/uDist) / b * (1. + 1.47/b);
    v = v*cos(a) + (perp/b)*sin(a);
  }

  for (int i = 0; i < STEPS; i++){
    if (farRay) break;
    float r  = length(p);
    float dt = clamp(.11*(r - .75), .03, 2.5);
    vec3 prev = p;
    v += -1.5*h2*p / pow(r, 5.) * dt;
    p += v*dt;

    if (prev.y*p.y < 0.){
      vec3 hit = mix(prev, p, prev.y/(prev.y - p.y));
      vec4 d = disk(hit, normalize(v));
      col += trans * d.rgb;
      trans *= 1. - d.a;
    }
    float r2 = dot(p, p);
    glow += dt / (r2*r2);
    if (r2 < 1.){ captured = true; break; }
    if (r2 > farR*farR && dot(p, v) > 0.) break;
    if (trans < .01) break;
  }

  if (!captured) col += trans * sky(normalize(v));
  if (!captured) col += uHot * min(glow, .6) * .035 * uBright;          // haze hugging the photon sphere

  fragColor = vec4(col, 1.);   // linear HDR; tone mapping happens after bloom
}
