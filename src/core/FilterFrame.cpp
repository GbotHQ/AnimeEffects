#include <QVector4D>
#include <QtMath>
#include "gl/Audit.h"
#include "gl/Global.h"
#include "gl/Util.h"
#include "gl/ExtendShader.h"
#include "img/BlendMode.h"
#include "core/FilterFrame.h"
#include "core/ImageKey.h"
#include "core/VirtualTexture.h"

namespace {

static const char* kFullscreenVert =
    "#version 330 \n"
    "in vec4 inPosition;"
    "in vec2 inTexCoord;"
    "uniform vec2 uScreenSize;"
    "uniform vec2 uImageSize;"
    "uniform vec2 uTexCoordOffset;"
    "out vec2 vTexCoord;"
    "out vec2 vDestCoord;"
    "void main() {"
    "  gl_Position = inPosition;"
    "  vDestCoord = vec2(uScreenSize.x * (inPosition.x + 1.0) * 0.5, uScreenSize.y * (inPosition.y + 1.0) * 0.5);"
    "  vTexCoord = (inTexCoord + uTexCoordOffset) / uImageSize;"
    "}";

// Plain premultiplied passthrough used by the blur ladder: downsampling and upsampling
// must average premultiplied samples (no unpremultiply, no uColor).
static const char* kResampleFrag =
    "#version 330 \n"
    "uniform sampler2D uTexture;"
    "in vec2 vTexCoord;"
    "layout(location = 0, index = 0) out vec4 oFragColor;"
    "void main() {"
    "  oFragColor = texture(uTexture, vTexCoord);"
    "}";

// The HSV pass and the per-blend present passes share the layer fragment shader source
// (single source of truth for the HSV math and the blend functions). The composite texture
// is premultiplied, so PREMULTIPLIED_INPUT is enabled.

// Separable 1D Gaussian pass. sigma = radius/2, taps = ceil(3*sigma).
// The composite texture is premultiplied; averaging premultiplied samples is correct.
// The sigma floor is a small epsilon (not a visible radius): below the epsilon a
// radius renders as a 3-tap kernel whose off-center weights are ~0, i.e. identity, so
// interpolations can ramp in from zero without a step (FilterFrame::kMinActiveBlurRadius
// matches this floor).
static const char* kBlurFrag =
    "#version 330 \n"
    "uniform vec4 uColor;"
    "uniform sampler2D uTexture;"
    "uniform vec2 uTexelSize;"
    "uniform vec2 uBlurDirection;"
    "uniform float uBlurRadius;"
    "in vec2 vTexCoord;"
    "layout(location = 0, index = 0) out vec4 oFragColor;"
    "void main() {"
    "  float sigma = max(uBlurRadius * 0.5, 0.001);"
    "  int taps = int(ceil(sigma * 3.0));"
    "  vec4 c = vec4(0.0);"
    "  float wsum = 0.0;"
    "  for (int i = -taps; i <= taps; ++i) {"
    "    float x = float(i);"
    "    float w = exp(-(x * x) / (2.0 * sigma * sigma));"
    "    c += w * texture(uTexture, vTexCoord + uBlurDirection * (x * uTexelSize));"
    "    wsum += w;"
    "  }"
    "  oFragColor = uColor * (c / wsum);"
    "}";

// WAVE DEFORM pass. Evaluates a two-wave field in the node's CONTENT space and
// samples the composite at the displaced coordinate.
//
// Everything below is in content pixels: vDestCoord is a composite pixel, and
// uScreenToLayer maps it to the layer's image pixels (or the folder's local
// frame), so the wave is measured against the ARTWORK, not the screen - it stays
// put while the camera zooms or the layer rotates. uLayerToScreen maps the
// displaced coordinate back. Both are the exact matrices the layer was drawn
// with, which is why the deformation cannot drift from the content.
//
// The two deform modes are the two things a wave can do to an image:
//   * uWaveMode == 1 (Sway): displace ACROSS the travel direction by the field's
//     height - cloth, hair, flags;
//   * otherwise (Ripple): displace ALONG the field's gradient - water, ripples,
//     heat haze, the refraction offset Wallpaper Engine's water effects use.
// `crest` shapes the sine and its derivative together, so a sharp crest has a
// sharp slope instead of a sharp displacement with a smooth slope.
static const char* kWaveFrag =
    "#version 330 \n"
    "uniform sampler2D uTexture;"
    "uniform vec2 uScreenSize;"
    "uniform mat3 uLayerToScreen;"
    "uniform mat3 uScreenToLayer;"
    "uniform vec2 uClampMin;"
    "uniform vec2 uClampMax;"
    "uniform vec4 uWaveA;" // strength px, wavelength px, angle rad, phase cycles
    "uniform vec4 uWaveB;" // mix 0..1, crest, dual angle rad, dual scale
    "uniform vec2 uWaveC;" // speed cycles/s, document seconds
    "uniform int uWaveMode;" // 0 ripple, 1 sway
    "uniform sampler2D uAmountMask;"
    "uniform vec4 uAmountMaskRect;" // content x, y, w, h
    "uniform sampler2D uTimeMask;"
    "uniform vec4 uTimeMaskRect;"
    "uniform float uTimeMaskCycles;"
    "in vec2 vDestCoord;"
    "layout(location = 0, index = 0) out vec4 oFragColor;"
    "const float kTau = 6.28318530717958647692;"
    "float waveSin(float p, float e) {"
    "  float s = sin(p);"
    "  return sign(s) * pow(abs(s), e);"
    "}"
    "float maskAt(sampler2D aMask, vec4 aRect, vec2 q) {"
    "  vec2 uv = (q - aRect.xy) / aRect.zw;"
    "  if (uv.x < 0.0 || 1.0 < uv.x || uv.y < 0.0 || 1.0 < uv.y) return 0.0;"
    "  return texture(aMask, uv).r;"
    "}"
    "float waveCos(float p, float e) {"
    "  float s = sin(p);"
    "  return e * pow(max(abs(s), 1.0e-3), e - 1.0) * cos(p);"
    "}"
    "void main() {"
    "  vec2 q = (uScreenToLayer * vec3(vDestCoord, 1.0)).xy;"
    "  float wavelength = max(uWaveA.y, 1.0e-3);"
    "  float wavelength2 = max(wavelength * uWaveB.w, 1.0e-3);"
    "  float phase = uWaveA.w + uWaveC.x * uWaveC.y;"
    // the TIME OFFSET mask delays this pixel's phase; the AMOUNT mask scales how
    // far it may move. Both are uniform branches, so an unmasked filter pays for
    // neither the sample nor the arithmetic.
    "  if (uTimeMaskCycles != 0.0) {"
    "    phase += maskAt(uTimeMask, uTimeMaskRect, q) * uTimeMaskCycles;"
    "  }"
    "  float amountScale = 1.0;"
    "  if (uAmountMaskRect.z > 0.0) {"
    "    amountScale = maskAt(uAmountMask, uAmountMaskRect, q);"
    "  }"
    "  vec2 dir1 = vec2(cos(uWaveA.z), sin(uWaveA.z));"
    "  vec2 dir2 = vec2(cos(uWaveA.z + uWaveB.z), sin(uWaveA.z + uWaveB.z));"
    // The second wave crosses the first and drifts at its own rate; the quarter
    // cycle offset keeps the pair from collapsing into one sine.
    "  float phase1 = kTau * (dot(q, dir1) / wavelength - phase);"
    "  float phase2 = kTau * (dot(q, dir2) / wavelength2 - phase * 1.37 + 0.25);"
    "  float amount2 = uWaveB.x;"
    "  float crest = uWaveB.y;"
    "  float weight = 1.0 / (1.0 + amount2);"
    "  vec2 offset;"
    "  if (uWaveMode == 1) {"
    "    vec2 across1 = vec2(-dir1.y, dir1.x);"
    "    float height = waveSin(phase1, crest) + amount2 * waveSin(phase2, crest);"
    "    offset = (uWaveA.x * weight * amountScale) * height * across1;"
    "  } else {"
    "    vec2 gradient = waveCos(phase1, crest) * dir1"
    "      + amount2 * waveCos(phase2, crest) * dir2 * (wavelength / wavelength2);"
    "    offset = (uWaveA.x * weight * amountScale) * gradient;"
    "  }"
    "  vec2 samplePos = q + offset;"
    // The clamp protects a pixel that IS content: a displaced sample there may not
    // leave the content rectangle, so the edge texels are stretched instead of a
    // hole opening (this is an image effect's texture clamp). It must NOT be
    // applied to every pixel of the composite: a layer covers a part of the
    // screen, and clamping the pixels outside its rectangle would smear its edge
    // texel over the whole viewport. Those pixels sample q + offset untouched.
    // The inside test carries half a content texel of slack: a content pixel's q
    // is a texel CENTRE (k + 0.5) recovered through a float matrix, so an exact
    // comparison against the box's own 0.5-inset edge can miss by one ULP - and a
    // missed clamp is a tear, which is exactly what the box exists to prevent.
    // The slack also covers the half-texel band that belongs to the last content
    // texel but lies outside the inset box.
    "  const float kContentEdgeSlack = 0.5;"
    "  if (uClampMax.x > uClampMin.x && uClampMax.y > uClampMin.y"
    "      && all(greaterThanEqual(q, uClampMin - vec2(kContentEdgeSlack)))"
    "      && all(lessThanEqual(q, uClampMax + vec2(kContentEdgeSlack)))) {"
    "    samplePos = clamp(samplePos, uClampMin, uClampMax);"
    "  }"
    "  vec2 pixel = (uLayerToScreen * vec3(samplePos, 1.0)).xy;"
    "  vec2 uv = clamp(pixel / uScreenSize, vec2(0.0), vec2(1.0));"
    "  oFragColor = texture(uTexture, uv);"
    "}";
// MASKED BLUR MIX: `mix(sharp, blurred, mask)`, premultiplied in and out. The mask is
// sampled in the node's content space, exactly like the wave pass and the HSV amount
// mask, so one painted field means the same thing to every filter.
static const char* kMixFrag =
    "#version 330 \n"
    "uniform sampler2D uTexture;"      // sharp
    "uniform sampler2D uSecondTexture;" // blurred
    "uniform sampler2D uMixMask;"
    "uniform vec4 uMixMaskRect;"
    "uniform mat3 uScreenToLayer;"
    "in vec2 vDestCoord;"
    "layout(location = 0, index = 0) out vec4 oFragColor;"
    "void main() {"
    "  vec4 sharp = texture(uTexture, vDestCoord / vec2(textureSize(uTexture, 0)));"
    "  vec4 blurred = texture(uSecondTexture, vDestCoord / vec2(textureSize(uSecondTexture, 0)));"
    "  vec2 q = (uScreenToLayer * vec3(vDestCoord, 1.0)).xy;"
    "  vec2 uv = (q - uMixMaskRect.xy) / uMixMaskRect.zw;"
    "  float amount = (uv.x < 0.0 || 1.0 < uv.x || uv.y < 0.0 || 1.0 < uv.y) ? 1.0 : texture(uMixMask, uv).r;"
    // the field says how much of the BLUR applies: 1 = fully blurred, 0 = sharp
    "  oFragColor = mix(sharp, blurred, amount);"
    "}";

// MASK PREVIEW: adds the tint where the field DEVIATES from its neutral value, so a
// fresh (neutral) field tints nothing and a painted area reads at a glance. The
// content is premultiplied, and the tint adds colour without touching alpha, so it
// lands inside the artwork only.
static const char* kTintFrag =
    "#version 330 \n"
    "uniform sampler2D uTexture;"
    "uniform sampler2D uTintMask;"
    "uniform vec4 uTintMaskRect;"
    "uniform vec4 uTintColor;"   // rgb + strength
    "uniform float uTintNeutral;"
    "uniform mat3 uScreenToLayer;"
    "in vec2 vDestCoord;"
    "layout(location = 0, index = 0) out vec4 oFragColor;"
    "void main() {"
    "  vec4 color = texture(uTexture, vDestCoord / vec2(textureSize(uTexture, 0)));"
    "  vec2 q = (uScreenToLayer * vec3(vDestCoord, 1.0)).xy;"
    "  vec2 uv = (q - uTintMaskRect.xy) / uTintMaskRect.zw;"
    "  if (0.0 <= uv.x && uv.x <= 1.0 && 0.0 <= uv.y && uv.y <= 1.0) {"
    "    float value = texture(uTintMask, uv).r;"
    "    float deviation = abs(value - uTintNeutral);"
    "    color.rgb += uTintColor.rgb * (deviation * uTintColor.a);"
    "  }"
    "  oFragColor = color;"
    "}";


// OUTLINE filter: JFA-assisted content-space disk dilation of the composite alpha.
// The formula is the continuous-coverage residual from the product decision:
//   out = src + C_o * clamp(O*mask,0,1) * (D_W[a] - a)
// in premultiplied float, where D_W[a](u) = sup{ a(v) : ||M^-1(v-u)|| <= W }.
// The GPU approximates D_W with JFA nearest material seeds (under the content
// metric G = M^-T M^-1). Seeds are pixels with alpha > 0 whose 5x5
// least-squares plane gradient is non-trivial, plus zero-normal "ridge" seeds
// for 1-px lines/dots (whose symmetric centre gradient is zero). The jump pass
// keeps the nearest seed plus the most angularly-different candidate (so a
// nearby weaker arm or a corner's normal fan cannot hide a stronger/opposing
// source). The composite samples the bilinear alpha field from the PIXEL along
// the inward normal, the direction to the seed, and an angular fan at radius W
// (all taps stay inside the disk; no threshold/knee), plus the seed-anchored
// chord for interior thin features. Measured against the exact CPU oracle on
// the acceptance fixtures the residual is <= 10/255 on smooth AA contours and
// <= 21/255 on a few grazing pixels of a hard AA hole tail.
static const char* kOutlineSeedFrag =
    "#version 330 \n"
    "uniform sampler2D uTexture;"
    "uniform vec2 uFrameSize;"
    "uniform mat3 uLayerToScreen;"
    "uniform float uGradEps;"
    "in vec2 vDestCoord;"
    "layout(location = 0) out vec4 oCand0;"
    "layout(location = 1) out vec4 oCand1;"
    "float alphaAt(vec2 p) {"
    "  vec2 uv = clamp(p / uFrameSize, vec2(0.0), vec2(1.0));"
    "  return texture(uTexture, uv).a;"
    "}"
    "void main() {"
    "  float a0 = alphaAt(vDestCoord);"
    // 5x5 least-squares plane gradient (weights d / 50 per axis): a 1-px
    // central difference at an antialiased margin sees only one nonzero
    // neighbour and turns the normal axis-aligned; the wider stencil recovers
    // the local edge direction. Only pixels with alpha > 0 seed, so the seed
    // cloud is the material itself, not a halo outside the support.
    "  vec2 gF = vec2(0.0);"
    "  for (int dy = -2; dy <= 2; ++dy) {"
    "    for (int dx = -2; dx <= 2; ++dx) {"
    "      gF += vec2(float(dx), float(dy))"
    "          * alphaAt(vDestCoord + vec2(float(dx), float(dy)));"
    "    }"
    "  }"
    "  gF /= 50.0;"
    "  mat2 L = mat2(uLayerToScreen[0].xy, uLayerToScreen[1].xy);"
    "  vec2 gC = transpose(L) * gF;"
    "  float len = length(gC);"
    "  vec4 invalid = vec4(-1000000.0, -1000000.0, 0.0, 0.0);"
    "  oCand0 = invalid;"
    "  oCand1 = invalid;"
    "  bool hasAlpha = a0 > 0.0;"
    "  if (hasAlpha && len > uGradEps) {"
    "    vec2 nC = gC / len;"
    "    oCand0 = vec4(vDestCoord, nC);"
    "  } else if (hasAlpha) {"
    // A flat ridge (a 1-px line/dot centre has zero symmetric gradient) still
    // needs a seed of its own: store it with a zero normal; the composite
    // derives the pixel->seed direction when it samples this point seed.
    "    float aR = alphaAt(vDestCoord + vec2(1.0, 0.0));"
    "    float aL = alphaAt(vDestCoord - vec2(1.0, 0.0));"
    "    float aU = alphaAt(vDestCoord + vec2(0.0, 1.0));"
    "    float aD = alphaAt(vDestCoord - vec2(0.0, 1.0));"
    "    float diff = max(max(abs(aR - a0), abs(aL - a0)),"
    "                     max(abs(aU - a0), abs(aD - a0)));"
    "    if (diff > 1.0e-6) {"
    "      oCand0 = vec4(vDestCoord, 0.0, 0.0);"
    "    }"
    "  }"
    "}";

static const char* kOutlineJumpFrag =
    "#version 330 \n"
    "uniform sampler2D uCand0;"
    "uniform sampler2D uCand1;"
    "uniform int uSizeW;"
    "uniform int uSizeH;"
    "uniform int uStep;"
    "uniform mat3 uScreenToLayer;"
    "in vec2 vDestCoord;"
    "layout(location = 0) out vec4 oC0;"
    "layout(location = 1) out vec4 oC1;"
    "bool validSeed(vec4 c) { return c.x > -100000.0; }"
    "float seedDist2(vec4 c) {"
    "  if (!validSeed(c)) return 1.0e30;"
    "  vec2 d = c.xy - vDestCoord;"
    "  vec2 dc = (uScreenToLayer * vec3(d, 0.0)).xy;"
    "  return dot(dc, dc);"
    "}"
    "bool closerSeed(vec4 a, float da, vec4 b, float db) {"
    "  if (db >= 1.0e29) return true;"
    "  float eps = max(1.0e-5, db * 1.0e-6);"
    "  if (da < db - eps) return true;"
    "  if (da > db + eps) return false;"
    "  if (a.x != b.x) return a.x < b.x;"
    "  return a.y < b.y;"
    "}"
    "vec4 unitNormal(vec4 c) {"
    "  vec4 outC = c;"
    "  float l = length(c.zw);"
    "  if (l > 1.0e-4) outC.zw = c.zw / l; else outC.zw = vec2(0.0);"
    "  return outC;"
    "}"
    "bool sameNormal(vec4 a, vec4 b) {"
    "  vec2 na = unitNormal(a).zw;"
    "  vec2 nb = unitNormal(b).zw;"
    "  bool za = dot(na, na) < 0.25;"
    "  bool zb = dot(nb, nb) < 0.25;"
    "  if (za || zb) return za && zb;"
    // 60 degrees: nearby seeds on the same side of a curved/cornered edge
    // merge so the second candidate slot stays available for an opposing
    // source (unequal-alpha arms, concave pockets, a stronger neighbour).
    "  return dot(na, nb) > 0.5;"
    "}"
    "void considerB1(vec4 c, float d, vec4 b0, inout vec4 b1, inout float d1) {"
    "  if (!validSeed(c) || !validSeed(b0) || sameNormal(c, b0)) return;"
    "  if (!validSeed(b1)) { b1 = c; d1 = d; return; }"
    "  vec2 n0 = unitNormal(b0).zw;"
    "  float dotC = dot(unitNormal(c).zw, n0);"
    "  float dot1 = dot(unitNormal(b1).zw, n0);"
    "  float eps = 1.0e-4;"
    "  if (dotC < dot1 - eps || (abs(dotC - dot1) <= eps && closerSeed(c, d, b1, d1))) {"
    "    b1 = c; d1 = d;"
    "  }"
    "}"
    "void addCand(inout vec4 b0, inout float d0, inout vec4 b1, inout float d1, vec4 raw) {"
    "  if (!validSeed(raw)) return;"
    "  vec4 c = unitNormal(raw);"
    "  float d = seedDist2(c);"
    "  if (d >= 1.0e29) return;"
    "  if (validSeed(b0) && sameNormal(c, b0)) {"
    "    if (closerSeed(c, d, b0, d0)) { b0 = c; d0 = d; }"
    "    return;"
    "  }"
    "  if (!validSeed(b0)) { b0 = c; d0 = d; return; }"
    "  if (closerSeed(c, d, b0, d0)) {"
    "    vec4 old0 = b0; float oldD = d0;"
    "    b0 = c; d0 = d;"
    "    if (validSeed(b1) && sameNormal(b1, b0)) { b1 = vec4(-1000000.0, -1000000.0, 0.0, 0.0); d1 = 1.0e30; }"
    "    considerB1(old0, oldD, b0, b1, d1);"
    "    return;"
    "  }"
    "  considerB1(c, d, b0, b1, d1);"
    "}"
    "vec4 invalidCand() { return vec4(-1000000.0, -1000000.0, 0.0, 0.0); }"
    "void main() {"
    "  ivec2 p = ivec2(floor(vDestCoord));"
    "  vec4 b0 = invalidCand(); vec4 b1 = invalidCand();"
    "  float d0 = 1.0e30; float d1 = 1.0e30;"
    "  for (int dy = -1; dy <= 1; ++dy) {"
    "    for (int dx = -1; dx <= 1; ++dx) {"
    "      ivec2 q = p + ivec2(dx, dy) * uStep;"
    "      if (q.x < 0 || q.y < 0 || q.x >= uSizeW || q.y >= uSizeH) continue;"
    "      addCand(b0, d0, b1, d1, texelFetch(uCand0, q, 0));"
    "      addCand(b0, d0, b1, d1, texelFetch(uCand1, q, 0));"
    "    }"
    "  }"
    "  oC0 = b0;"
    "  oC1 = b1;"
    "}";

static const char* kOutlineCompositeFrag =
    "#version 330 \n"
    "uniform sampler2D uTexture;"
    "uniform sampler2D uCand0;"
    "uniform sampler2D uCand1;"
    "uniform sampler2D uMask;"
    "uniform vec4 uMaskRect;"
    "uniform mat3 uLayerToScreen;"
    "uniform mat3 uScreenToLayer;"
    "uniform vec2 uFrameSize;"
    "uniform float uWidth;"
    "uniform float uOpacity;"
    "uniform vec3 uColor;"
    "in vec2 vDestCoord;"
    "layout(location = 0, index = 0) out vec4 oFragColor;"
    "float alphaAtContent(vec2 qc) {"
    "  vec2 pf = (uLayerToScreen * vec3(qc, 1.0)).xy;"
    "  vec2 uv = clamp(pf / uFrameSize, vec2(0.0), vec2(1.0));"
    "  return texture(uTexture, uv).a;"
    "}"
    "void tapC(inout float D, vec2 qC, vec2 nC, float s, float sMin, float sMax) {"
    "  float sc = clamp(s, sMin, sMax);"
    "  D = max(D, alphaAtContent(qC + nC * sc));"
    "}"
    "void tapR(inout float D, vec2 pc, vec2 nC, float t) {"
    "  float sc = clamp(t, 0.0, uWidth);"
    "  D = max(D, alphaAtContent(pc + nC * sc));"
    "}"
    "void evalDirection(inout float D, vec2 pc, vec2 dir, float dc) {"
    "  tapR(D, pc, dir, uWidth);"
    // Angular fan around the endpoint at a fixed 0.12-content-px arc step: a
    // stored/grid normal is accurate to a fraction of a pixel's tangential
    // offset, and on a 1-px antialiased ramp that offset otherwise costs tens
    // of alpha levels at the outer contour.
    "  float fanStep = min(0.12, 0.12 / max(uWidth, 1.0));"
    "  for (int i = 1; i <= 8; ++i) {"
    "    float ang = fanStep * float(i);"
    "    float cs = cos(ang);"
    "    float sn = sin(ang);"
    "    tapR(D, pc, vec2(cs * dir.x - sn * dir.y, sn * dir.x + cs * dir.y), uWidth);"
    "    tapR(D, pc, vec2(cs * dir.x + sn * dir.y, -sn * dir.x + cs * dir.y), uWidth);"
    "  }"
    "  tapR(D, pc, dir, uWidth * 0.75);"
    "  tapR(D, pc, dir, uWidth * 0.50);"
    "  tapR(D, pc, dir, uWidth * 0.25);"
    "  tapR(D, pc, dir, dc);"
    "  tapR(D, pc, dir, dc - 2.0);"
    "  tapR(D, pc, dir, dc - 1.5);"
    "  tapR(D, pc, dir, dc - 1.0);"
    "  tapR(D, pc, dir, dc - 0.5);"
    "  tapR(D, pc, dir, dc - 0.25);"
    "  tapR(D, pc, dir, dc + 0.25);"
    "  tapR(D, pc, dir, dc + 0.5);"
    "  tapR(D, pc, dir, dc + 0.75);"
    "  tapR(D, pc, dir, dc + 1.0);"
    "  tapR(D, pc, dir, dc + 1.5);"
    "  tapR(D, pc, dir, dc + 2.0);"
    "  tapR(D, pc, dir, 0.25);"
    "  tapR(D, pc, dir, 0.5);"
    "  tapR(D, pc, dir, 0.75);"
    "  tapR(D, pc, dir, 1.0);"
    "  tapR(D, pc, dir, 1.5);"
    "  tapR(D, pc, dir, 2.0);"
    "  tapR(D, pc, dir, 3.0);"
    "  tapR(D, pc, dir, 4.0);"
    "}"
    "void evalCand(inout float D, vec2 pc, vec4 c) {"
    "  if (c.x < -100000.0) return;"
    "  vec2 nC = c.zw;"
    "  float nl = length(nC);"
    "  vec2 qC = (uScreenToLayer * vec3(c.xy, 1.0)).xy;"
    "  vec2 v = pc - qC;"
    "  float dl = length(v);"
    "  if (dl < 1.0e-4) {"
    "    D = max(D, alphaAtContent(qC));"
    "  }"
    // Direction from the pixel to the nearest material seed: robust at
    // convex corners (where the stored normal is the corner bisector but the
    // pixel sits in a different part of the normal cone) and at a ridge seed
    // whose stored normal is zero.
    "  if (dl > 1.0e-4) {"
    "    evalDirection(D, pc, (qC - pc) / dl, dl);"
    "  }"
    "  if (nl < 0.25) {"
    "    if (dl <= uWidth)"
    "      D = max(D, alphaAtContent(qC));"
    "    return;"
    "  }"
    "  nC /= nl;"
    "  if (dl > 1.0e-4) {"
    // The stored gradient normal at the seed: exact shifted profile for a
    // smooth monotone edge.
    "    evalDirection(D, pc, nC, dl);"
    "  }"
    "  float along = dot(v, nC);"
    "  float perp2 = dot(v, v) - along * along;"
    "  float w2 = uWidth * uWidth;"
    // Keep the seed-anchored chord too: every sample stays inside the disk and
    // captures an interior feature the pixel-directed rays can miss.
    "  if (perp2 <= w2 + 1.0e-4) {"
    "    float h = sqrt(max(0.0, w2 - perp2));"
    "    float sMin = along - h;"
    "    float sMax = along + h;"
    "    tapC(D, qC, nC, sMax, sMin, sMax);"
    "    tapC(D, qC, nC, sMin, sMin, sMax);"
    "    tapC(D, qC, nC, along, sMin, sMax);"
    "    tapC(D, qC, nC, mix(sMin, sMax, 0.25), sMin, sMax);"
    "    tapC(D, qC, nC, mix(sMin, sMax, 0.50), sMin, sMax);"
    "    tapC(D, qC, nC, mix(sMin, sMax, 0.75), sMin, sMax);"
    "  }"
    "}"
    "void main() {"
    "  vec2 uv = clamp(vDestCoord / uFrameSize, vec2(0.0), vec2(1.0));"
    "  vec4 src = texture(uTexture, uv);"
    "  vec2 pc = (uScreenToLayer * vec3(vDestCoord, 1.0)).xy;"
    "  float D = src.a;"
    "  evalCand(D, pc, texelFetch(uCand0, ivec2(floor(vDestCoord)), 0));"
    "  evalCand(D, pc, texelFetch(uCand1, ivec2(floor(vDestCoord)), 0));"
    "  float excess = max(0.0, D - src.a);"
    "  float mask = 1.0;"
    "  if (uMaskRect.z > 0.0) {"
    "    vec2 muv = (pc - uMaskRect.xy) / uMaskRect.zw;"
    "    if (0.0 <= muv.x && muv.x <= 1.0 && 0.0 <= muv.y && muv.y <= 1.0)"
    "      mask = texture(uMask, muv).r;"
    "  }"
    "  float cov = clamp(uOpacity * mask, 0.0, 1.0) * excess;"
    "  vec4 outColor = src + vec4(uColor * cov, cov);"
    "  oFragColor = clamp(outColor, vec4(0.0), vec4(1.0));"
    "}";

// THE NODE'S OWN MATTE, applied to a FOLDER's isolated composite, lives in
// assets/shaders/LayerMaskFrag.glsl: it includes LayerSampling.glsl and reads the
// field through sampleMask, because a folder matte and a layer matte must be one
// filter (and because a pageable matte has no full chain to read).

} // namespace

namespace core {

bool MaskInput::isValid() const {
    // A PAGED field is only a source while its page stack can be bound: a stack with no coarse
    // chain or no page table has no field at all, and the pass would sample texture 0 (the
    // texture member is a completeness binding only, see WavePass.h).
    return (texture != 0 || (paged != nullptr && paged->isBindable())) && !rect.isEmpty();
}

FilterFrame::FilterFrame():
    mSize(), mAcquired(), mFramebuffers(), mTextures(), mFramebuffersL(), mTexturesL(), mFramebuffersL2(),
    mTexturesL2(), mPassShaders(), mIndices(GL_ELEMENT_ARRAY_BUFFER) {
    createQuadBuffers();
    createShaders();
}

FilterFrame::~FilterFrame() = default; // mPassShaders/mPresentShaders free themselves

static void fCreateLadderLevel(
    std::array<QScopedPointer<gl::Framebuffer>, FilterFrame::kMaxLadderLevels>& aFbs,
    std::array<QScopedPointer<gl::Texture>, FilterFrame::kMaxLadderLevels>& aTexs, const QSize& aSize, int aLevel
) {
    const QSize ls(qMax(1, aSize.width() >> aLevel), qMax(1, aSize.height() >> aLevel));
    aFbs[aLevel - 1].reset(new gl::Framebuffer());
    aTexs[aLevel - 1].reset(new gl::Texture());
    aTexs[aLevel - 1]->create(ls);
    aTexs[aLevel - 1]->setFilter(GL_LINEAR);
    aTexs[aLevel - 1]->setWrap(GL_CLAMP_TO_EDGE);
    aFbs[aLevel - 1]->setColorAttachment(0, aTexs[aLevel - 1]->id());
    XC_ASSERT(aFbs[aLevel - 1]->isComplete());
}

void FilterFrame::ensureLadder(int aLevel) {
    XC_ASSERT(aLevel >= 1 && aLevel <= kMaxLadderLevels);
    for (int l = 1; l <= aLevel; ++l) {
        if (!mTexturesL[l - 1])
            fCreateLadderLevel(mFramebuffersL, mTexturesL, mSize, l);
        // the second chain exists only for the Gaussian ping-pong, which happens at
        // the deepest level of each blurApply call, so L2 is created only there
        if (l == aLevel && !mTexturesL2[l - 1])
            fCreateLadderLevel(mFramebuffersL2, mTexturesL2, mSize, l);
    }
}

void FilterFrame::appendSlot(const QSize& aSize) {
    const int i = (int)mFramebuffers.size();
    mFramebuffers.emplace_back(new gl::Framebuffer());
    mTextures.emplace_back(new gl::Texture());
    mTextures[i]->create(aSize);
    mTextures[i]->setFilter(GL_LINEAR);
    mTextures[i]->setWrap(GL_CLAMP_TO_EDGE);
    mFramebuffers[i]->setColorAttachment(0, mTextures[i]->id());
    XC_ASSERT(mFramebuffers[i]->isComplete());
}

void FilterFrame::resize(const QSize& aSize) {
    if (aSize == mSize)
        return;
    mSize = aSize;
    // Lazy pool: nothing is allocated until a filter is actually used (the first
    // acquire creates the initial batch of slots, the ladder path creates its targets
    // on demand). On a size change the existing targets are freed so the next use
    // re-creates them at the new size.
    mFramebuffers.clear();
    mTextures.clear();
    for (int i = 0; i < kMaxLadderLevels; ++i) {
        mFramebuffersL[i].reset();
        mTexturesL[i].reset();
        mFramebuffersL2[i].reset();
        mTexturesL2[i].reset();
    }
    for (int i = 0; i < 2; ++i) {
        mOutlineFbo[i].reset();
        for (int c = 0; c < 2; ++c)
            mOutlineTex[i][c].reset();
    }
    mOutlineChecked = false;
    mOutlineUsable = false;
    mAcquired = 0;
}

void FilterFrame::clearAll() {
    if (mSize.isEmpty())
        return;
    auto& ggl = gl::Global::functions();
    static const GLenum attachments[] = {GL_COLOR_ATTACHMENT0};
    for (int i = 0; i < (int)mFramebuffers.size(); ++i) {
        mFramebuffers[i]->bind();
        ggl.glDrawBuffers(1, attachments);
        gl::Util::setViewportAsActualPixels(mSize);
        gl::Util::resetRenderState();
        ggl.glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
        ggl.glClear(GL_COLOR_BUFFER_BIT);
        mFramebuffers[i]->release();
    }
}

int FilterFrame::acquire() {
    // Lazy first use: the pool starts empty (no FBOs are allocated for a scene that
    // never uses a filter). The first acquire allocates the initial batch up front so
    // common nesting depths don't re-enter GL allocation once per acquire.
    if (mFramebuffers.empty()) {
        XC_ASSERT(!mSize.isEmpty());
        mFramebuffers.reserve(kDefaultSlots);
        mTextures.reserve(kDefaultSlots);
        for (int i = 0; i < kDefaultSlots; ++i)
            appendSlot(mSize);
    }
    // composite nesting depth is unbounded (a folder/layer chain with active keys holds one
    // slot per level on the ladder path, two when direct-blurred), so grow the pool on
    // demand instead of overflowing a fixed array
    if (mAcquired >= (int)mFramebuffers.size()) {
        XC_ASSERT(!mSize.isEmpty());
        appendSlot(mSize);
    }
    return mAcquired++;
}

void FilterFrame::release(int aSlot) {
    (void)aSlot;
    XC_ASSERT(mAcquired > 0);
    --mAcquired;
}

GLuint FilterFrame::framebuffer(int aSlot) const {
    XC_ASSERT(aSlot >= 0 && aSlot < (int)mFramebuffers.size());
    return mFramebuffers[aSlot]->id();
}

GLuint FilterFrame::texture(int aSlot) const {
    XC_ASSERT(aSlot >= 0 && aSlot < (int)mTextures.size());
    return mTextures[aSlot]->id();
}

void FilterFrame::bind(int aSlot) {
    mFramebuffers[aSlot]->bind();
}

int FilterFrame::blurLadderLevel(float aRadiusX, float aRadiusY, const QSize& aCompositeSize) {
    float r = std::max(aRadiusX, aRadiusY);
    int level = 0;
    while (r > kDirectBlurRadius && level < kMaxLadderLevels) {
        r *= 0.5f;
        ++level;
    }
    if (level == 0)
        return 0;
    // both axes must stay meaningful at the reduced level; otherwise the downsample
    // would over-blur the weak axis, so fall back to the direct two-pass blur
    const float scale = (float)(1 << level);
    if (aRadiusX / scale < 1.0f || aRadiusY / scale < 1.0f)
        return 0;
    // the reduced buffer must stay at least 2x2
    while ((aCompositeSize.width() >> level) < 2 || (aCompositeSize.height() >> level) < 2) {
        --level;
        if (level == 0)
            return 0;
    }
    return level;
}

GLuint FilterFrame::blurApply(
    int aCompositeSlot, const QVector2D& aDirX, float aRadiusX, const QVector2D& aDirY, float aRadiusY) {
    const int level = blurLadderLevel(aRadiusX, aRadiusY, mSize);
    XC_ASSERT(level > 0);
    ensureLadder(level);
    const float scale = (float)(1 << level);
    auto& ggl = gl::Global::functions();

    // each ladder pass draws into a stale target; blend is enabled in drawQuad, so the
    // target must be cleared first (the direct blur path clears its slots the same way)
    auto runPass = [&](GLuint aTargetFbo, GLuint aSrcTex, Kind aKind, const BlurParams& aBlur,
                       const QSizeF& aTarget, const QSizeF& aSrc, bool aFlipY) {
        ggl.glBindFramebuffer(GL_FRAMEBUFFER, aTargetFbo);
        gl::Util::setViewportAsActualPixels(aTarget.toSize());
        gl::Util::resetRenderState();
        ggl.glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
        ggl.glClear(GL_COLOR_BUFFER_BIT);
        drawQuad(aSrcTex, aKind, QList<int>(), aBlur, 1.0f, false, aTarget, aSrc, aFlipY);
    };

    // 1. downsample the composite through the ladder down to level `level`
    QSize srcSize = mSize;
    GLuint srcTex = texture(aCompositeSlot);
    for (int l = 1; l <= level; ++l) {
        const QSize dstSize(mSize.width() >> l, mSize.height() >> l);
        runPass(ladderFramebuffer(l), srcTex, Kind_Resample, BlurParams(), QSizeF(dstSize), QSizeF(srcSize),
            l == 1);
        srcTex = ladderTexture(l);
        srcSize = dstSize;
    }

    // 2. separable Gaussian at the reduced level (ping-pong between the level chains)
    FilterFrame::BlurParams h, v;
    h.direction = aDirX;
    h.radiusTexels = aRadiusX / scale;
    v.direction = aDirY;
    v.radiusTexels = aRadiusY / scale;
    runPass(ladderFramebuffer2(level), ladderTexture(level), Kind_Blur, h, QSizeF(srcSize), QSizeF(srcSize),
        false);
    runPass(ladderFramebuffer(level), ladderTexture2(level), Kind_Blur, v, QSizeF(srcSize), QSizeF(srcSize),
        false);

    // 3. upsample back up the ladder and into the composite slot (full size)
    for (int l = level - 1; l >= 1; --l) {
        const QSize dstSize(mSize.width() >> l, mSize.height() >> l);
        const QSize sSz(mSize.width() >> (l + 1), mSize.height() >> (l + 1));
        runPass(ladderFramebuffer(l), ladderTexture(l + 1), Kind_Resample, BlurParams(), QSizeF(dstSize),
            QSizeF(sSz), false);
    }
    runPass(framebuffer(aCompositeSlot), ladderTexture(1), Kind_Resample, BlurParams(), QSizeF(mSize),
        QSizeF(mSize.width() >> 1, mSize.height() >> 1), true);

    return texture(aCompositeSlot);
}

GLuint FilterFrame::blurTexture(
    int aTargetSlot, GLuint aSrcTexture, const QVector2D& aDirX, float aRadiusX,
    const QVector2D& aDirY, float aRadiusY
) {
    if (blurLadderLevel(aRadiusX, aRadiusY, mSize) > 0)
        return blurApply(aTargetSlot, aDirX, aRadiusX, aDirY, aRadiusY);

    // Direct two-pass path, rewritten against an explicit target slot so callers
    // can chain filters through scratch slots.
    BlurParams h;
    h.direction = QVector2D(aDirX.x(), -aDirX.y());
    h.radiusTexels = aRadiusX;
    BlurParams v;
    v.direction = QVector2D(aDirY.x(), -aDirY.y());
    v.radiusTexels = aRadiusY;

    ScopedSlot hSlot(*this);
    bind(hSlot.slot());
    gl::Util::setViewportAsActualPixels(size());
    gl::Util::resetRenderState();
    gl::Global::functions().glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    gl::Global::functions().glClear(GL_COLOR_BUFFER_BIT);
    drawQuad(aSrcTexture, Kind_Blur, QList<int>(), h, 1.0f);

    bind(aTargetSlot);
    gl::Util::setViewportAsActualPixels(size());
    gl::Util::resetRenderState();
    gl::Global::functions().glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    gl::Global::functions().glClear(GL_COLOR_BUFFER_BIT);
    drawQuad(hSlot.texture(), Kind_Blur, QList<int>(), v, 1.0f);
    return texture(aTargetSlot);
}

GLuint FilterFrame::waveTexture(int aTargetSlot, GLuint aSrcTexture, const WavePassParams& aWave) {
    bind(aTargetSlot);
    gl::Util::setViewportAsActualPixels(size());
    gl::Util::resetRenderState();
    gl::Global::functions().glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    gl::Global::functions().glClear(GL_COLOR_BUFFER_BIT);
    drawQuad(
        aSrcTexture, Kind_Wave, QList<int>(), BlurParams(), 1.0f, false, QSizeF(), QSizeF(), false,
        img::BlendMode_Normal, 0, &aWave
    );
    return texture(aTargetSlot);
}


bool FilterFrame::ensureOutlineTargets() {
    if (mOutlineChecked)
        return mOutlineUsable;
    mOutlineChecked = true;
    mOutlineUsable = false;
    if (mSize.isEmpty())
        return false;
    if (qEnvironmentVariableIsSet("AE_OUTLINE_DISABLE_GL")) {
        if (!mOutlineUnavailableLogged) {
            qWarning("Outline filter unavailable: JFA render targets disabled by AE_OUTLINE_DISABLE_GL; passing source through");
            mOutlineUnavailableLogged = true;
        }
        return false;
    }
    auto cleanup = [this]() {
        for (int i = 0; i < 2; ++i) {
            mOutlineFbo[i].reset();
            for (int c = 0; c < 2; ++c)
                mOutlineTex[i][c].reset();
        }
    };
    bool ok = true;
    for (int p = 0; p < 2 && ok; ++p) {
        for (int c = 0; c < 2; ++c) {
            auto tex = std::make_unique<gl::Texture>();
            tex->create(mSize, nullptr, GL_RGBA, GL_RGBA32F, GL_FLOAT);
            if (tex->id() == 0) {
                ok = false;
                break;
            }
            tex->setFilter(GL_NEAREST);
            tex->setWrap(GL_CLAMP_TO_EDGE);
            mOutlineTex[p][c] = std::move(tex);
        }
    }
    if (ok) {
        for (int p = 0; p < 2; ++p) {
            auto fbo = std::make_unique<gl::Framebuffer>();
            fbo->setColorAttachment(0, mOutlineTex[p][0]->id());
            fbo->setColorAttachment(1, mOutlineTex[p][1]->id());
            if (!fbo->isComplete() || gl::Global::functions().glGetError() != GL_NO_ERROR) {
                ok = false;
                break;
            }
            mOutlineFbo[p] = std::move(fbo);
        }
    }
    if (!ok) {
        cleanup();
        if (!mOutlineUnavailableLogged) {
            qWarning(
                "Outline filter unavailable: RGBA32F JFA targets could not be allocated/completed; passing source through"
            );
            mOutlineUnavailableLogged = true;
        }
        return false;
    }
    mOutlineUsable = true;
    return true;
}

bool FilterFrame::outlineAvailable() { return ensureOutlineTargets(); }

int FilterFrame::outlinePassCountForSize(const QSize& aSize) {
    const int maxSide = std::max(1, std::max(aSize.width(), aSize.height()));
    int start = 1;
    while (start * 2 <= maxSide)
        start *= 2;
    int jumps = 0;
    for (int s = start; s >= 1; s >>= 1)
        ++jumps;
    return 1 + jumps + 1 + 1; // seed + jumps + extra resolve + composite
}

GLuint FilterFrame::outlineTexture(int aTargetSlot, GLuint aSrcTexture, const OutlinePassParams& aOutline) {
    if (mSize.isEmpty())
        return aSrcTexture;
    auto& ggl = gl::Global::functions();
    if (!aOutline.invertible || !(aOutline.width > 0.0f) || !ensureOutlineTargets()) {
        copyTexture(aTargetSlot, aSrcTexture);
        return texture(aTargetSlot);
    }
    if (!gl::audit::texture(0, aSrcTexture, "uTexture", "FilterFrame"))
        return texture(aTargetSlot);
    if (aOutline.mask.isValid())
        (void)gl::audit::texture(3, aOutline.mask.texture, "uMask", "FilterFrame");

    std::array<gl::Vector4, 4> positions;
    positions[0].set(-1.0f, -1.0f, 0.0f, 1.0f);
    positions[1].set(-1.0f, 1.0f, 0.0f, 1.0f);
    positions[2].set(1.0f, 1.0f, 0.0f, 1.0f);
    positions[3].set(1.0f, -1.0f, 0.0f, 1.0f);
    std::array<gl::Vector2, 4> texCoords;
    texCoords[0].set(0.0f, 0.0f);
    texCoords[1].set(0.0f, (float)mSize.height());
    texCoords[2].set((float)mSize.width(), (float)mSize.height());
    texCoords[3].set((float)mSize.width(), 0.0f);

    auto drawFullscreen = [&](gl::EasyShaderProgram& aShader) {
        aShader.bind();
        // kFullscreenVert derives vDestCoord / vTexCoord from these shared
        // uniforms; every pass using it must supply the destination size.
        aShader.setUniformValue("uScreenSize", QSizeF(mSize));
        aShader.setUniformValue("uImageSize", QSizeF(mSize));
        aShader.setUniformValue("uTexCoordOffset", QVector2D(0.0f, 0.0f));
        aShader.setAttributeArray("inPosition", positions.data(), 4);
        aShader.setAttributeArray("inTexCoord", texCoords.data(), 4);
        gl::Util::drawElements(GL_TRIANGLE_STRIP, GL_UNSIGNED_INT, mIndices);
        aShader.release();
    };
    auto prepareTarget = [&](GLuint aFbo, int aAttachments) {
        ggl.glBindFramebuffer(GL_FRAMEBUFFER, aFbo);
        GLenum attachments[2] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1};
        ggl.glDrawBuffers(aAttachments, attachments);
        gl::Util::setViewportAsActualPixels(mSize);
        gl::Util::resetRenderState();
        ggl.glDisable(GL_BLEND);
    };

    // 1. seed pass into ping-pong slot 0 (both attachments overwritten)
    prepareTarget(mOutlineFbo[0]->id(), 2);
    {
        auto& shader = mPassShaders[Kind_OutlineSeed];
        shader.bind();
        ggl.glActiveTexture(GL_TEXTURE0);
        ggl.glBindTexture(GL_TEXTURE_2D, aSrcTexture);
        shader.setUniformValue("uTexture", 0);
        shader.setUniformValue("uFrameSize", QSizeF(mSize));
        shader.setUniformValue("uLayerToScreen", waveAffine3(aOutline.layerToScreen));
        shader.setUniformValue("uGradEps", 1.0e-6f);
        shader.release();
        drawFullscreen(shader);
    }

    // 2. JFA jump sequence (full screen extent) + one extra step-1 resolve pass
    const int maxSide = std::max(mSize.width(), mSize.height());
    int start = 1;
    while (start * 2 <= maxSide)
        start *= 2;
    std::vector<int> steps;
    for (int s = start; s >= 1; s >>= 1)
        steps.push_back(s);
    steps.push_back(1);
    int cur = 0;
    for (int step : steps) {
        const int dst = 1 - cur;
        prepareTarget(mOutlineFbo[dst]->id(), 2);
        auto& shader = mPassShaders[Kind_OutlineJump];
        shader.bind();
        ggl.glActiveTexture(GL_TEXTURE0);
        ggl.glBindTexture(GL_TEXTURE_2D, mOutlineTex[cur][0]->id());
        ggl.glActiveTexture(GL_TEXTURE1);
        ggl.glBindTexture(GL_TEXTURE_2D, mOutlineTex[cur][1]->id());
        shader.setUniformValue("uCand0", 0);
        shader.setUniformValue("uCand1", 1);
        shader.setUniformValue("uSizeW", mSize.width());
        shader.setUniformValue("uSizeH", mSize.height());
        shader.setUniformValue("uStep", step);
        shader.setUniformValue("uScreenToLayer", waveAffine3(aOutline.screenToLayer));
        shader.release();
        drawFullscreen(shader);
        cur = dst;
    }

    // 3. composite pass into the output slot, blending disabled, premultiplied in/out
    prepareTarget(framebuffer(aTargetSlot), 1);
    {
        auto& shader = mPassShaders[Kind_OutlineComposite];
        shader.bind();
        ggl.glActiveTexture(GL_TEXTURE0);
        ggl.glBindTexture(GL_TEXTURE_2D, aSrcTexture);
        ggl.glActiveTexture(GL_TEXTURE1);
        ggl.glBindTexture(GL_TEXTURE_2D, mOutlineTex[cur][0]->id());
        ggl.glActiveTexture(GL_TEXTURE2);
        ggl.glBindTexture(GL_TEXTURE_2D, mOutlineTex[cur][1]->id());
        const bool hasMask = aOutline.mask.isValid() && aOutline.mask.texture != 0;
        if (hasMask) {
            ggl.glActiveTexture(GL_TEXTURE3);
            ggl.glBindTexture(GL_TEXTURE_2D, aOutline.mask.texture);
        }
        ggl.glActiveTexture(GL_TEXTURE0);
        shader.setUniformValue("uTexture", 0);
        shader.setUniformValue("uCand0", 1);
        shader.setUniformValue("uCand1", 2);
        shader.setUniformValue("uMask", 3);
        shader.setUniformValue(
            "uMaskRect",
            hasMask ? QVector4D(
                float(aOutline.mask.rect.x()), float(aOutline.mask.rect.y()),
                float(aOutline.mask.rect.width()), float(aOutline.mask.rect.height())
            ) : QVector4D(0.0f, 0.0f, 0.0f, 0.0f)
        );
        shader.setUniformValue("uLayerToScreen", waveAffine3(aOutline.layerToScreen));
        shader.setUniformValue("uScreenToLayer", waveAffine3(aOutline.screenToLayer));
        shader.setUniformValue("uFrameSize", QSizeF(mSize));
        shader.setUniformValue("uWidth", aOutline.width);
        shader.setUniformValue("uOpacity", aOutline.opacity);
        shader.setUniformValue("uColor", aOutline.color);
        shader.release();
        drawFullscreen(shader);
    }

    ggl.glActiveTexture(GL_TEXTURE0);
    ggl.glBindTexture(GL_TEXTURE_2D, 0);
    ggl.glDisable(GL_BLEND);
    return texture(aTargetSlot);
}

GLuint FilterFrame::hsvTexture(
    int aTargetSlot, GLuint aSrcTexture, const QList<int>& aHSV, const MaskInput& aMask,
    const QMatrix4x4& aScreenToLayer
) {
    bind(aTargetSlot);
    gl::Util::setViewportAsActualPixels(size());
    gl::Util::resetRenderState();
    gl::Global::functions().glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    gl::Global::functions().glClear(GL_COLOR_BUFFER_BIT);
    drawQuad(
        aSrcTexture, Kind_HSV, aHSV, BlurParams(), 1.0f, true, QSizeF(), QSizeF(), false, img::BlendMode_Normal, 0,
        nullptr, aMask.isValid() ? &aMask : nullptr, aScreenToLayer
    );
    return texture(aTargetSlot);
}

// defined next to createShaders(); this pass needs it earlier
static void fBuildLayerDrawingVariant(
    gl::EasyShaderProgram& aShader, const QString& aBlendFunc, int aIsClippee, int aUseHSV, int aPremultiplied,
    int aNonSeparable, int aPremultipliedSrc, int aUseHsvMask
);

GLuint FilterFrame::copyTexture(int aTargetSlot, GLuint aSrcTexture) {
    bind(aTargetSlot);
    gl::Util::setViewportAsActualPixels(size());
    gl::Util::resetRenderState();
    gl::Global::functions().glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    gl::Global::functions().glClear(GL_COLOR_BUFFER_BIT);
    drawQuad(
        aSrcTexture, Kind_Resample, QList<int>(), BlurParams(), 1.0f, false, QSizeF(), QSizeF(), false,
        img::BlendMode_Normal, 0
    );
    return texture(aTargetSlot);
}

GLuint FilterFrame::tintTexture(
    int aTargetSlot, GLuint aSrcTexture, const MaskInput& aMask, const QMatrix4x4& aScreenToLayer,
    const QColor& aColor
) {
    bind(aTargetSlot);
    gl::Util::setViewportAsActualPixels(size());
    gl::Util::resetRenderState();
    gl::Global::functions().glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    gl::Global::functions().glClear(GL_COLOR_BUFFER_BIT);
    drawQuad(
        aSrcTexture, Kind_Tint, QList<int>(), BlurParams(), 1.0f, false, QSizeF(), QSizeF(), false,
        img::BlendMode_Normal, 0, nullptr, nullptr, aScreenToLayer, 0, nullptr, &aMask, aColor
    );
    return texture(aTargetSlot);
}

GLuint FilterFrame::maskTexture(
    int aTargetSlot, GLuint aSrcTexture, GLuint aMaskTexture, const QRectF& aMaskRect,
    const QMatrix4x4& aScreenToLayer
) {
    MaskInput mask;
    mask.texture = aMaskTexture;
    mask.rect = aMaskRect;
    mask.neutral = 1.0f;
    return maskTexture(aTargetSlot, aSrcTexture, mask, aScreenToLayer);
}

GLuint FilterFrame::maskTexture(
    int aTargetSlot, GLuint aSrcTexture, const MaskInput& aMask, const QMatrix4x4& aScreenToLayer
) {
    bind(aTargetSlot);
    gl::Util::setViewportAsActualPixels(size());
    gl::Util::resetRenderState();
    gl::Global::functions().glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    gl::Global::functions().glClear(GL_COLOR_BUFFER_BIT);
    drawQuad(
        aSrcTexture, Kind_LayerMask, QList<int>(), BlurParams(), 1.0f, false, QSizeF(), QSizeF(), false,
        img::BlendMode_Normal, 0, nullptr, nullptr, aScreenToLayer, 0, nullptr, nullptr, QColor(), &aMask
    );
    return texture(aTargetSlot);
}

GLuint FilterFrame::maskOverlayTexture(
    int aTargetSlot, GLuint aSrcTexture, GLuint aMaskTexture, const QRectF& aMaskRect,
    const QMatrix4x4& aScreenToLayer, const QColor& aOverlayColor
) {
    MaskInput mask;
    mask.texture = aMaskTexture;
    mask.rect = aMaskRect;
    return maskOverlayTexture(aTargetSlot, aSrcTexture, mask, aScreenToLayer, aOverlayColor);
}

GLuint FilterFrame::maskOverlayTexture(
    int aTargetSlot, GLuint aSrcTexture, const MaskInput& aMask, const QMatrix4x4& aScreenToLayer,
    const QColor& aOverlayColor
) {
    bind(aTargetSlot);
    gl::Util::setViewportAsActualPixels(size());
    gl::Util::resetRenderState();
    gl::Global::functions().glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    gl::Global::functions().glClear(GL_COLOR_BUFFER_BIT);
    drawQuad(
        aSrcTexture, Kind_MaskOverlay, QList<int>(), BlurParams(), 1.0f, false, QSizeF(), QSizeF(), false,
        img::BlendMode_Normal, 0, nullptr, nullptr, aScreenToLayer, 0, nullptr, nullptr, aOverlayColor, &aMask
    );
    return texture(aTargetSlot);
}

GLuint FilterFrame::mixTexture(
    int aTargetSlot, GLuint aSharpTexture, GLuint aBlurredTexture, const MaskInput& aMask,
    const QMatrix4x4& aScreenToLayer
) {
    bind(aTargetSlot);
    gl::Util::setViewportAsActualPixels(size());
    gl::Util::resetRenderState();
    gl::Global::functions().glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    gl::Global::functions().glClear(GL_COLOR_BUFFER_BIT);
    drawQuad(
        aSharpTexture, Kind_Mix, QList<int>(), BlurParams(), 1.0f, false, QSizeF(), QSizeF(), false,
        img::BlendMode_Normal, 0, nullptr, nullptr, aScreenToLayer, aBlurredTexture, &aMask
    );
    return texture(aTargetSlot);
}

gl::EasyShaderProgram& FilterFrame::hsvMaskShader() {
    if (!mHsvMaskShader) {
        mHsvMaskShader.reset(new gl::EasyShaderProgram());
        fBuildLayerDrawingVariant(*mHsvMaskShader.data(), QStringLiteral("BlendNormal"), 0, 1, 1, 0, 0, 1);
    }
    return *mHsvMaskShader;
}

void FilterFrame::createQuadBuffers() {
    static const GLuint kIndices[4] = {0, 1, 3, 2};
    mIndices.resetData(4, GL_STATIC_DRAW, kIndices);
}

static void fBuildLayerDrawingVariant(
    gl::EasyShaderProgram& aShader, const QString& aBlendFunc, int aIsClippee, int aUseHSV, int aPremultiplied,
    int aNonSeparable, int aPremultipliedSrc, int aUseHsvMask = 0
) {
    gl::ExtendShader source;
    if (!source.openFromFileVert(QStringLiteral(":/shaders/LayerDrawingVert.glsl"))) {
        XC_FATAL_ERROR(QStringLiteral("FileIO Error"), QStringLiteral("Failed to open vertex shader file."), source.log());
    }
    if (!source.openFromFileFrag(QStringLiteral(":/shaders/LayerDrawingFrag.glsl"))) {
        XC_FATAL_ERROR(QStringLiteral("FileIO Error"), QStringLiteral("Failed to open fragment shader file."), source.log());
    }
    source.setVariationValue(QStringLiteral("BLEND_FUNC"), aBlendFunc);
    source.setVariationValue(QStringLiteral("BLEND_NONSEPARABLE"), aNonSeparable ? QStringLiteral("1") : QStringLiteral("0"));
    source.setVariationValue(QStringLiteral("BLEND_PREMULTIPLIED_SRC"), aPremultipliedSrc ? QStringLiteral("1") : QStringLiteral("0"));
    source.setVariationValue(QStringLiteral("IS_CLIPPEE"), aIsClippee ? QStringLiteral("1") : QStringLiteral("0"));
    source.setVariationValue(QStringLiteral("USE_HSV"), aUseHSV ? QStringLiteral("1") : QStringLiteral("0"));
    source.setVariationValue(QStringLiteral("USE_HSV_MASK"), aUseHsvMask ? QStringLiteral("1") : QStringLiteral("0"));
    source.setVariationValue(QStringLiteral("PREMULTIPLIED_INPUT"), aPremultiplied ? QStringLiteral("1") : QStringLiteral("0"));
    if (!source.resolveVariation()) {
        XC_FATAL_ERROR(QStringLiteral("OpenGL Error"), QStringLiteral("Failed to resolve shader variation."), source.log());
    }
    if (!aShader.setAllSource(source)) {
        XC_FATAL_ERROR(QStringLiteral("OpenGL Error"), QStringLiteral("Failed to compile shader."), aShader.log());
    }
    if (!aShader.link()) {
        XC_FATAL_ERROR(QStringLiteral("OpenGL Error"), QStringLiteral("Failed to link shader."), aShader.log());
    }
}

namespace {

// One fullscreen fragment pass from a shader FILE, with one variation switched on or off.
// The file is expanded (LayerSampling.glsl's #include) and varied before compilation, which is
// what lets the mask passes share one source between their full-texture and paged variants.
void fBuildFullscreenFileVariant(
    gl::EasyShaderProgram& aShader, const char* aFragFile, const char* aVariation, bool aValue,
    const char* aWhat
) {
    gl::ExtendShader source;
    source.openFromTextVert(QString::fromUtf8(kFullscreenVert));
    if (!source.openFromFileFrag(QString::fromUtf8(aFragFile))) {
        XC_FATAL_ERROR(QStringLiteral("FileIO Error"), QStringLiteral("Failed to open %1.").arg(QString::fromUtf8(aWhat)), source.log());
    }
    source.setVariationValue(QString::fromUtf8(aVariation),
                             aValue ? QStringLiteral("1") : QStringLiteral("0"));
    if (!source.resolveVariation()) {
        XC_FATAL_ERROR(QStringLiteral("OpenGL Error"), QStringLiteral("Failed to resolve %1.").arg(QString::fromUtf8(aWhat)), source.log());
    }
    if (!aShader.setAllSource(source)) {
        XC_FATAL_ERROR(QStringLiteral("OpenGL Error"), QStringLiteral("Failed to compile %1.").arg(aWhat), aShader.log());
    }
    if (!aShader.link()) {
        XC_FATAL_ERROR(QStringLiteral("OpenGL Error"), QStringLiteral("Failed to link %1.").arg(aWhat), aShader.log());
    }
}

} // namespace

gl::EasyShaderProgram& FilterFrame::maskOverlayShader() {
    if (!mMaskOverlayPaged) {
        auto shader = std::make_unique<gl::EasyShaderProgram>();
        fBuildFullscreenFileVariant(
            *shader, ":/shaders/MaskOverlayFrag.glsl", "MASK_VIRTUAL_TEXTURE", true, "mask overlay shader"
        );
        mMaskOverlayPaged.reset(shader.release());
    }
    return *mMaskOverlayPaged;
}

gl::EasyShaderProgram& FilterFrame::layerMaskPagedShader() {
    if (!mLayerMaskPaged) {
        auto shader = std::make_unique<gl::EasyShaderProgram>();
        fBuildFullscreenFileVariant(
            *shader, ":/shaders/LayerMaskFrag.glsl", "MASK_VIRTUAL_TEXTURE", true, "paged layer mask shader"
        );
        mLayerMaskPaged.reset(shader.release());
    }
    return *mLayerMaskPaged;
}

void FilterFrame::createShaders() {
    auto build = [this](int aIndex, const char* aVert, const char* aFrag) {
        gl::EasyShaderProgram& shader = mPassShaders[aIndex];
        if (!shader.setVertexSource(QString::fromUtf8(aVert))) {
            XC_FATAL_ERROR(QStringLiteral("OpenGL Error"), QStringLiteral("Failed to compile vertex shader."), shader.log());
        }
        if (!shader.setFragmentSource(QString::fromUtf8(aFrag))) {
            XC_FATAL_ERROR(QStringLiteral("OpenGL Error"), QStringLiteral("Failed to compile fragment shader."), shader.log());
        }
        if (!shader.link()) {
            XC_FATAL_ERROR(QStringLiteral("OpenGL Error"), QStringLiteral("Failed to link shader."), shader.log());
        }
    };
    build(Kind_Blur, kFullscreenVert, kBlurFrag);
    build(Kind_Resample, kFullscreenVert, kResampleFrag);
    build(Kind_Wave, kFullscreenVert, kWaveFrag);
    build(Kind_Mix, kFullscreenVert, kMixFrag);
    build(Kind_Tint, kFullscreenVert, kTintFrag);
    build(Kind_OutlineSeed, kFullscreenVert, kOutlineSeedFrag);
    build(Kind_OutlineJump, kFullscreenVert, kOutlineJumpFrag);
    build(Kind_OutlineComposite, kFullscreenVert, kOutlineCompositeFrag);

    // THE FOLDER MATTE'S FULL-TEXTURE VARIANT, from the same file as the paged one
    // (layerMaskPagedShader): both read the field through sampleMask, so paging is a
    // residency change and not a filter change.
    fBuildFullscreenFileVariant(
        mPassShaders[Kind_LayerMask], ":/shaders/LayerMaskFrag.glsl", "MASK_VIRTUAL_TEXTURE", false,
        "layer mask shader"
    );

    // THE RUBYLITH'S FULL-TEXTURE VARIANT, from the same file as the paged one (maskOverlayShader)
    fBuildFullscreenFileVariant(
        mPassShaders[Kind_MaskOverlay], ":/shaders/MaskOverlayFrag.glsl", "MASK_VIRTUAL_TEXTURE", false,
        "mask overlay shader"
    );

    // HSV pass: shared layer fragment shader with variations
    fBuildLayerDrawingVariant(mPassShaders[Kind_HSV], QStringLiteral("BlendNormal"), 0, 1, 1, 0, 0);
}

gl::EasyShaderProgram& FilterFrame::presentShader(img::BlendMode aMode) {
    XC_ASSERT(aMode < img::BlendMode_TERM);
    if (!mPresentShaders[aMode]) {
        mPresentShaders[aMode].reset(new gl::EasyShaderProgram());
        auto shader = mPresentShaders[aMode].data();
        auto blendFunc = QStringLiteral("Blend") + img::getBlendFuncNameFromBlendMode(aMode);
        fBuildLayerDrawingVariant(
            *shader, blendFunc, 0, 0, 1, img::isNonSeparableBlendMode(aMode) ? 1 : 0,
            img::isPremultipliedSrcBlendMode(aMode) ? 1 : 0
        );
    }
    return *mPresentShaders[aMode];
}

gl::EasyShaderProgram& FilterFrame::presentHSVShader(img::BlendMode aMode) {
    XC_ASSERT(aMode < img::BlendMode_TERM);
    if (!mPresentHSVShaders[aMode]) {
        mPresentHSVShaders[aMode].reset(new gl::EasyShaderProgram());
        auto shader = mPresentHSVShaders[aMode].data();
        auto blendFunc = QStringLiteral("Blend") + img::getBlendFuncNameFromBlendMode(aMode);
        fBuildLayerDrawingVariant(
            *shader, blendFunc, 0, 1, 1, img::isNonSeparableBlendMode(aMode) ? 1 : 0,
            img::isPremultipliedSrcBlendMode(aMode) ? 1 : 0
        );
    }
    return *mPresentHSVShaders[aMode];
}

void FilterFrame::drawQuad(
    GLuint aSrcTexture, Kind aKind, const QList<int>& aHSV, const BlurParams& aBlur, float aOpacity,
    bool aNeedHSV, const QSizeF& aTargetSize, const QSizeF& aSrcSize, bool aFlipY, img::BlendMode aPresentBlend,
    GLuint aPresentDest, const WavePassParams* aWave, const MaskInput* aHsvMask, const QMatrix4x4& aScreenToLayer,
    GLuint aSecondTexture, const MaskInput* aMixMask, const MaskInput* aTintMask, const QColor& aTintColor,
    const MaskInput* aLayerMask
) {
    if (mSize.isEmpty())
        return;

    // THE PASS'S SAMPLED SET, named before ANY state is touched (this pass sets the blend func and
    // the viewport, so the refusal must come first). Every id here is a caller's own resource - a
    // layer's texture, a filter mask's chain, a matte's page stack - and a null one is the fault
    // class this audit exists for: reported once with the pass named, and the draw is skipped
    // rather than handed to the driver.
    {
        bool present = gl::audit::texture(0, aSrcTexture, "uTexture", "FilterFrame");
        if (aPresentBlend != img::BlendMode_Normal && aPresentDest != aSrcTexture)
            present = gl::audit::texture(1, aPresentDest, "uDestTexture", "FilterFrame") && present;
        if (aKind == Kind_Mix)
            present = gl::audit::texture(1, aSecondTexture, "uSecondTexture", "FilterFrame") && present;
        if (aHsvMask)
            present = gl::audit::texture(3, aHsvMask->texture, "uHsvMask", "FilterFrame") && present;
        if (aMixMask)
            present = gl::audit::texture(2, aMixMask->texture, "uMixMask", "FilterFrame") && present;
        if (aTintMask)
            present = gl::audit::texture(1, aTintMask->texture, "uTintMask", "FilterFrame") && present;
        if (aWave && aWave->amountMask)
            present = gl::audit::texture(1, aWave->amountMask, "uAmountMask", "FilterFrame") && present;
        if (aWave && aWave->timeMask)
            present = gl::audit::texture(2, aWave->timeMask, "uTimeMask", "FilterFrame") && present;
        if (!present)
            return;
    }

    const QSizeF target = aTargetSize.isEmpty() ? QSizeF(mSize) : aTargetSize;
    const QSizeF src = aSrcSize.isEmpty() ? QSizeF(mSize) : aSrcSize;

    std::array<gl::Vector4, 4> positions;
    positions[0].set(-1.0f, -1.0f, 0.0f, 1.0f);
    positions[1].set(-1.0f, 1.0f, 0.0f, 1.0f);
    positions[2].set(1.0f, 1.0f, 0.0f, 1.0f);
    positions[3].set(1.0f, -1.0f, 0.0f, 1.0f);
    std::array<gl::Vector2, 4> texCoords;
    if (aFlipY) {
        texCoords[0].set(0.0f, (float)src.height());
        texCoords[1].set(0.0f, 0.0f);
        texCoords[2].set((float)src.width(), 0.0f);
        texCoords[3].set((float)src.width(), (float)src.height());
    } else {
        texCoords[0].set(0.0f, 0.0f);
        texCoords[1].set(0.0f, (float)src.height());
        texCoords[2].set((float)src.width(), (float)src.height());
        texCoords[3].set((float)src.width(), 0.0f);
    }

    auto& ggl = gl::Global::functions();
    gl::Util::setViewportAsActualPixels(target.toSize());
    gl::Util::resetRenderState();
    if (aKind == Kind_HSV) {
        // presentation passes draw the (unpremultiplied) composite onto the accumulated scene
        ggl.glEnable(GL_BLEND);
        ggl.glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    } else {
        // resample and blur passes read PREMULTIPLIED textures and write into freshly
        // cleared targets; SRC_ALPHA blending would multiply the premultiplied RGB by the
        // averaged alpha again and darken every semi-transparent texel, so write the
        // samples through unchanged
        ggl.glDisable(GL_BLEND);
    }

    ggl.glActiveTexture(GL_TEXTURE0);
    ggl.glBindTexture(GL_TEXTURE_2D, aSrcTexture);
    if (aKind == Kind_HSV) {
        // BlendNormal present reads the dest only as a dummy; the blend-aware present
        // samples the real captured scene instead (aPresentDest).
        const GLuint destTexture = (aPresentBlend != img::BlendMode_Normal) ? aPresentDest : aSrcTexture;
        // a blend-aware present texelFetches unit1 in LayerDrawingFrag.glsl; an unset
        // dest (0) would silently sample the default texture, so require the capture
        XC_ASSERT(aPresentBlend == img::BlendMode_Normal || aPresentDest != 0);
        ggl.glActiveTexture(GL_TEXTURE1);
        ggl.glBindTexture(GL_TEXTURE_2D, destTexture);
        ggl.glActiveTexture(GL_TEXTURE0);
    }

    // Presentation shader selection: when the composite content still needs its HSV
    // applied (a folder presenting its own keyed HSV), use the USE_HSV variant; otherwise
    // the content's HSV is already baked into the composite, so present with the per-mode
    // blend func and PREMULTIPLIED_INPUT (no identity-HSV round trip on the shader input).
    // A folder with BOTH its own HSV and a non-Normal blend mode needs the combined
    // USE_HSV + per-mode blend variant (the plain HSV pass is fixed to BlendNormal).
    gl::EasyShaderProgram* shader;
    if (aKind == Kind_HSV && aHsvMask) {
        // the per-pixel HSV adjustment; the mask's texture goes to unit 3 so the
        // present pass's unit 1 (the scene) is untouched
        shader = &hsvMaskShader();
    } else if (aKind == Kind_HSV && !aNeedHSV) {
        shader = &presentShader(aPresentBlend);
    } else if (aKind == Kind_HSV && aNeedHSV && aPresentBlend != img::BlendMode_Normal) {
        shader = &presentHSVShader(aPresentBlend);
    } else if (aKind == Kind_MaskOverlay && aLayerMask && aLayerMask->paged) {
        shader = &maskOverlayShader();
    } else if (aKind == Kind_LayerMask && aLayerMask && aLayerMask->paged) {
        // a pageable matte has no full chain: its field comes from the mask's page stack
        shader = &layerMaskPagedShader();
    } else {
        shader = &mPassShaders[aKind];
    }
    shader->bind();
    shader->setAttributeArray("inPosition", positions.data(), 4);
    shader->setAttributeArray("inTexCoord", texCoords.data(), 4);

    QColor color(255, 255, 255, xc_clamp((int)(255 * aOpacity), 0, 255));
    shader->setUniformValue("uColor", color);
    shader->setUniformValue("uTexture", 0);
    shader->setUniformValue("uScreenSize", QSizeF(target));
    shader->setUniformValue("uImageSize", QSizeF(src));
    shader->setUniformValue("uTexCoordOffset", QVector2D(0, 0));

    if (aKind == Kind_HSV) {
        QMatrix4x4 ident;
        shader->setUniformValue("uViewMatrix", ident);
        shader->setUniformValue("uDestTexture", 1);
        if (aHsvMask) {
            ggl.glActiveTexture(GL_TEXTURE3);
            ggl.glBindTexture(GL_TEXTURE_2D, aHsvMask->texture);
            ggl.glActiveTexture(GL_TEXTURE0);
            shader->setUniformValue("uHsvMask", 3);
            shader->setUniformValue(
                "uHsvMaskRect",
                QVector4D(
                    float(aHsvMask->rect.x()), float(aHsvMask->rect.y()), float(aHsvMask->rect.width()),
                    float(aHsvMask->rect.height())
                )
            );
            shader->setUniformValue("uScreenToLayer", waveAffine3(aScreenToLayer));
        }
        if (aNeedHSV) {
            // per-pass HSV (folder presentation of its own key)
            shader->setUniformValue("setColor", bool(aHSV.size() > 3 ? aHSV[3] : 0));
            shader->setUniformValue("hue", (float)(aHSV.size() > 0 ? aHSV[0] : 0) / 360.0f);
            shader->setUniformValue("saturation", (float)(aHSV.size() > 1 ? aHSV[1] : 100) / 100.0f);
            shader->setUniformValue("value", (float)(aHSV.size() > 2 ? aHSV[2] : 100) / 100.0f);
        }
    } else if (aKind == Kind_Blur) {
        shader->setUniformValue("uTexelSize", QVector2D(1.0f / target.width(), 1.0f / target.height()));
        shader->setUniformValue("uBlurDirection", aBlur.direction);
        shader->setUniformValue("uBlurRadius", aBlur.radiusTexels);
    } else if (aKind == Kind_Mix) {
        // ONE branch: the bindings AND the uniforms (an earlier version split them,
        // and the second half sat in a dead `else if`, so the mix sampled the sharp
        // texture twice and every masked blur looked like "no blur anywhere")
        XC_PTR_ASSERT(aMixMask);
        ggl.glActiveTexture(GL_TEXTURE1);
        ggl.glBindTexture(GL_TEXTURE_2D, aSecondTexture);
        ggl.glActiveTexture(GL_TEXTURE2);
        ggl.glBindTexture(GL_TEXTURE_2D, aMixMask->texture);
        ggl.glActiveTexture(GL_TEXTURE0);
        shader->setUniformValue("uSecondTexture", 1);
        shader->setUniformValue("uMixMask", 2);
        shader->setUniformValue(
            "uMixMaskRect",
            QVector4D(
                float(aMixMask->rect.x()), float(aMixMask->rect.y()), float(aMixMask->rect.width()),
                float(aMixMask->rect.height())
            )
        );
        shader->setUniformValue("uScreenToLayer", waveAffine3(aScreenToLayer));
    } else if (aKind == Kind_Tint) {
        // the tint's field is the SAME channel every filter mask uses; `maskPreviewColor`
        // carries the tint
        XC_PTR_ASSERT(aTintMask);
        ggl.glActiveTexture(GL_TEXTURE1);
        ggl.glBindTexture(GL_TEXTURE_2D, aTintMask->texture);
        ggl.glActiveTexture(GL_TEXTURE0);
        shader->setUniformValue("uTintMask", 1);
        shader->setUniformValue(
            "uTintMaskRect",
            QVector4D(
                float(aTintMask->rect.x()), float(aTintMask->rect.y()), float(aTintMask->rect.width()),
                float(aTintMask->rect.height())
            )
        );
        shader->setUniformValue("uScreenToLayer", waveAffine3(aScreenToLayer));
        shader->setUniformValue(
            "uTintColor", QVector4D(aTintColor.redF(), aTintColor.greenF(), aTintColor.blueF(), aTintColor.alphaF())
        );
        shader->setUniformValue("uTintNeutral", aTintMask->neutral);
    } else if (aKind == Kind_MaskOverlay) {
        XC_PTR_ASSERT(aLayerMask);
        // the TWO variants read different sources, and their uniforms differ accordingly
        if (aLayerMask->paged) {
            aLayerMask->paged->bindMask(*shader);
        } else {
            ggl.glActiveTexture(GL_TEXTURE1);
            ggl.glBindTexture(GL_TEXTURE_2D, aLayerMask->texture);
            ggl.glActiveTexture(GL_TEXTURE0);
            shader->setUniformValue("uLayerMask", 1);
        }
        shader->setUniformValue("uLayerLodBias", core::ImageKey::layerLodBias());
        shader->setUniformValue(
            "uLayerMaskRect",
            QVector4D(
                float(aLayerMask->rect.x()), float(aLayerMask->rect.y()), float(aLayerMask->rect.width()),
                float(aLayerMask->rect.height())
            )
        );
        shader->setUniformValue("uScreenToLayer", waveAffine3(aScreenToLayer));
        shader->setUniformValue(
            "uOverlayColor", QVector4D(aTintColor.redF(), aTintColor.greenF(), aTintColor.blueF(), aTintColor.alphaF())
        );
    } else if (aKind == Kind_LayerMask) {
        XC_PTR_ASSERT(aLayerMask);
        if (aLayerMask->paged) {
            aLayerMask->paged->bindMask(*shader);
        } else {
            ggl.glActiveTexture(GL_TEXTURE1);
            ggl.glBindTexture(GL_TEXTURE_2D, aLayerMask->texture);
            ggl.glActiveTexture(GL_TEXTURE0);
            shader->setUniformValue("uLayerMask", 1);
        }
        // the reconstruction is LayerSampling.glsl's, so the pass states the same LOD bias a
        // layer mask does - otherwise the two mattes would pick different levels at the same zoom
        shader->setUniformValue("uLayerLodBias", core::ImageKey::layerLodBias());
        shader->setUniformValue(
            "uLayerMaskRect",
            QVector4D(
                float(aLayerMask->rect.x()), float(aLayerMask->rect.y()), float(aLayerMask->rect.width()),
                float(aLayerMask->rect.height())
            )
        );
        shader->setUniformValue("uScreenToLayer", waveAffine3(aScreenToLayer));
    } else if (aKind == Kind_Wave) {
        XC_PTR_ASSERT(aWave);
        const WavePassParams& wave = *aWave;
        // The masks are separate textures: unit 0 is the composite. An absent mask
        // is not bound and its rect is empty, which is the shader's own "do not
        // sample" switch.
        if (aWave->amountMask) {
            ggl.glActiveTexture(GL_TEXTURE1);
            ggl.glBindTexture(GL_TEXTURE_2D, aWave->amountMask);
        }
        if (aWave->timeMask) {
            ggl.glActiveTexture(GL_TEXTURE2);
            ggl.glBindTexture(GL_TEXTURE_2D, aWave->timeMask);
        }
        ggl.glActiveTexture(GL_TEXTURE0);
        shader->setUniformValue("uLayerToScreen", waveAffine3(wave.layerToScreen));
        shader->setUniformValue("uScreenToLayer", waveAffine3(wave.screenToLayer));
        shader->setUniformValue("uClampMin", wave.clampMin);
        shader->setUniformValue("uClampMax", wave.clampMax);
        shader->setUniformValue(
            "uWaveA",
            QVector4D(
                wave.strength, wave.wavelength, qDegreesToRadians(wave.angleDeg), wave.phase
            )
        );
        shader->setUniformValue(
            "uWaveB",
            QVector4D(wave.mix, wave.crest, qDegreesToRadians(wave.dualAngleDeg), wave.dualScale)
        );
        shader->setUniformValue("uWaveC", QVector2D(wave.speed, wave.seconds));
        shader->setUniformValue("uWaveMode", wave.deform == WaveKey::Deform_Sway ? 1 : 0);
        shader->setUniformValue("uAmountMask", 1);
        shader->setUniformValue(
            "uAmountMaskRect",
            wave.amountMask ? QVector4D(
                float(wave.amountMaskRect.x()), float(wave.amountMaskRect.y()),
                float(wave.amountMaskRect.width()), float(wave.amountMaskRect.height())
            ) : QVector4D(0.0f, 0.0f, 0.0f, 0.0f)
        );
        shader->setUniformValue("uTimeMask", 2);
        shader->setUniformValue(
            "uTimeMaskRect",
            wave.timeMask ? QVector4D(
                float(wave.timeMaskRect.x()), float(wave.timeMaskRect.y()),
                float(wave.timeMaskRect.width()), float(wave.timeMaskRect.height())
            ) : QVector4D(0.0f, 0.0f, 0.0f, 0.0f)
        );
        shader->setUniformValue("uTimeMaskCycles", wave.timeMask ? wave.timeMaskCycles : 0.0f);
    }

    gl::Util::drawElements(GL_TRIANGLE_STRIP, GL_UNSIGNED_INT, mIndices);
    shader->release();

    ggl.glActiveTexture(GL_TEXTURE0);
    ggl.glBindTexture(GL_TEXTURE_2D, 0);
    ggl.glDisable(GL_BLEND);
}

void FilterFrame::drawBlendPresent(
    GLuint aSrcTexture, img::BlendMode aMode, GLuint aDestTexture, float aOpacity
) {
    // a blurred layer's own HSV is already baked into its composite, so the present never
    // applies per-pass HSV; it only selects the blend func and the real dest capture
    drawQuad(aSrcTexture, Kind_HSV, QList<int>(), BlurParams(), aOpacity, false, QSizeF(), QSizeF(), false, aMode,
        aDestTexture);
}
} // namespace core
