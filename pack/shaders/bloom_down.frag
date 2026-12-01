// Bloom, step 1: halve the image with a 5-tap filter. When uThresh > 0 it also
// keeps only what is brighter than the threshold (used on the first step).

uniform sampler2D uTex;
uniform vec2  uResolution;
uniform float uThresh;

out vec4 fragColor;

void main(){
  vec2 uv = gl_FragCoord.xy / uResolution;
  vec2 t  = 1. / vec2(textureSize(uTex, 0));
  vec3 c = texture(uTex, uv).rgb * 4.;
  c += texture(uTex, uv + t*vec2(-1., -1.)).rgb + texture(uTex, uv + t*vec2( 1., -1.)).rgb
     + texture(uTex, uv + t*vec2(-1.,  1.)).rgb + texture(uTex, uv + t*vec2( 1.,  1.)).rgb;
  c /= 8.;
  if (uThresh > 0.){
    float L = max(c.r, max(c.g, c.b));
    c *= max(L - uThresh, 0.) / (L + 1e-4);
    c = min(c, vec3(6.));
  }
  fragColor = vec4(c, 1.);
}
