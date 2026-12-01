// Bloom, step 2: tent-filter upsample. Drawn additively onto the next larger
// level; uGain < 1 makes the widest levels fade so the hole stays dark.

uniform sampler2D uTex;
uniform vec2  uResolution;
uniform float uGain;

out vec4 fragColor;

void main(){
  vec2 uv = gl_FragCoord.xy / uResolution;
  vec2 t  = .5 / vec2(textureSize(uTex, 0));
  vec3 c = texture(uTex, uv + t*vec2(-2., 0.)).rgb + texture(uTex, uv + t*vec2(2., 0.)).rgb
         + texture(uTex, uv + t*vec2(0., -2.)).rgb + texture(uTex, uv + t*vec2(0., 2.)).rgb;
  c += 2.*(texture(uTex, uv + t*vec2(-1., -1.)).rgb + texture(uTex, uv + t*vec2( 1., -1.)).rgb
         + texture(uTex, uv + t*vec2(-1.,  1.)).rgb + texture(uTex, uv + t*vec2( 1.,  1.)).rgb);
  fragColor = vec4(c / 12. * uGain, 1.);
}
