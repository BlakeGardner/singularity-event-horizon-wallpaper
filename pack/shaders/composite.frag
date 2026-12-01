// Final pass: scene + bloom, tone map, gamma, dither.

uniform sampler2D uTex;        // HDR scene
uniform sampler2D uBloomTex;   // top of the bloom chain
uniform vec2  uResolution;
uniform float uTime;
uniform float uBloom;

out vec4 fragColor;

float hash21(vec2 p){ vec3 p3 = fract(vec3(p.xyx) * .1031); p3 += dot(p3, p3.yzx + 33.33); return fract((p3.x + p3.y) * p3.z); }

void main(){
  vec2 uv = gl_FragCoord.xy / uResolution;
  vec3 col = texture(uTex, uv).rgb + texture(uBloomTex, uv).rgb * uBloom * .45;

  // tone map on the peak channel so hue survives; only the very hottest gas goes white
  float L = max(col.r, max(col.g, col.b)) + 1e-5;
  col = col / L * (1. - exp(-L*1.2));
  col = mix(col, vec3(1.), pow(clamp(1. - exp(-L*.22), 0., 1.), 2.5));
  col = pow(col, vec3(.4545));
  col += (hash21(gl_FragCoord.xy + fract(uTime)*61.) - .5) / 255.;
  fragColor = vec4(col, 1.);
}
