// Every shader. In what it follows Blood's pkg/ui/linux/shaders.wgsl.inc (MIT, (c) 2026 Anomaly), NOTICE.md says.
// Colours come linear and premultiplied; the target encodes them.
struct Frame { size: vec2f, scale: f32, cut: f32 }  // points; pixels a point here; and what the letters were cut for
struct Quad { rect: vec4f, clip: vec4f, kind: u32, flags: u32, radii: vec2u, border: vec2u, fill: vec2u, second: vec2u, shadow: vec2u }
struct Tri { a: vec2f, b: vec2f, c: vec2f, ink: vec2u, ink_b: vec2u, ink_c: vec2u, info: vec4u }
struct Stroke { ctrl: vec4f, end: vec4f, arc: vec2u, ink: vec2u, info: vec4u }
struct Picture { rect: vec4f, clip: vec4f, uv: vec4f, tint: vec2u, id: u32, flags: u32 }
struct Glyph { pos: vec2f, size: vec2f, at: vec2f, share: f32, pad: f32, ink: vec4f }  // pixels; its place and size in the sheet

@group(0) @binding(0) var<uniform> u: Frame;
@group(0) @binding(1) var<storage, read> quads: array<Quad>;
@group(0) @binding(2) var<storage, read> tris: array<Tri>;
@group(0) @binding(3) var<storage, read> strokes: array<Stroke>;
@group(0) @binding(4) var<storage, read> glyphs: array<Glyph>;
@group(0) @binding(5) var<storage, read> pictures: array<Picture>;
@group(0) @binding(6) var linear: sampler;
@group(1) @binding(0) var tex: texture_2d<f32>;   // the letter sheet, a picture, or what a blur reads
@group(1) @binding(1) var haze: texture_2d<f32>;
@group(1) @binding(2) var edge: texture_2d<f32>;
@group(1) @binding(3) var<uniform> blur: Blur;

// The strip under the soft ends is a third of the screen's scale: what is drawn into it is averaged, never sampled thin.
override STRIP: bool = false;

fn half4(v: vec2u) -> vec4f { return vec4f(unpack2x16float(v.x), unpack2x16float(v.y)); }
fn place(pt: vec2f) -> vec4f { return vec4f(pt.x / u.size.x * 2.0 - 1.0, 1.0 - pt.y / u.size.y * 2.0, 0.0, 1.0); }
fn corner(v: u32) -> vec2f { return vec2f(f32((0x1Au >> v) & 1u), f32((0x34u >> v) & 1u)); }

// ---------- boxes ----------
struct BoxOut { @builtin(position) pos: vec4f, @location(0) pt: vec2f, @location(1) @interpolate(flat) i: u32 }
const PLAIN = 2u;

@vertex fn quad_vs(@builtin(vertex_index) v: u32, @builtin(instance_index) i: u32) -> BoxOut {
    let q = quads[i];
    let sh = half4(q.shadow);
    var pad = 1.5;
    if (q.kind == 0u && sh.w > 0.001) { pad = sh.x * 2.4 + abs(sh.y) + 2.0; }
    if ((q.flags & PLAIN) != 0u) { pad = select(0.0, 1.0 / u.scale, STRIP); }
    let pt = q.rect.xy - pad + corner(v) * (q.rect.zw + 2.0 * pad);
    return BoxOut(place(pt), pt, i);
}

fn erf(x: f32) -> f32 {
    let a = abs(x);
    let t = 1.0 / (1.0 + 0.3275911 * a);
    return sign(x) * (1.0 - (((((1.061405429 * t - 1.453152027) * t) + 1.421413741) * t - 0.284496736) * t + 0.254829592) * t * exp(-a * a));
}
// How far outside a round-cornered box `p` is, from the box's middle.
fn outside(p: vec2f, half_size: vec2f, r: f32) -> f32 {
    let q = abs(p) - half_size + r;
    return length(max(q, vec2f(0.0))) + min(max(q.x, q.y), 0.0) - r;
}
// The shade a round-cornered box throws: a Gaussian's integral along its edge, bent at the corners.
fn shade(p: vec2f, half_size: vec2f, r: f32, sigma: f32) -> f32 {
    let s = max(sigma * 0.5, 0.5);
    let k = 1.0 / (1.41421356 * s);
    let q = abs(p) - half_size + r;
    let d = outside(p, half_size, r);
    let flat_edge = 0.5 * (1.0 - erf(d * k));
    let bent = mix(0.5 * (1.0 - erf((d + 1.5 * s * s / max(r, 1e-3)) * k)), flat_edge, 0.6666667);
    let w = select(select(0.0, clamp(0.5 + q.y * 0.5 / s, 0.0, 1.0), q.x > 0.0), clamp(0.5 + q.x * 0.5 / s, 0.0, 1.0), q.y > 0.0);
    return clamp(mix(flat_edge, bent, select(w, 1.0, q.x > 0.0 && q.y > 0.0)), 0.0, 1.0);
}
// A ramp's noise, under half an 8-bit step as the target encodes it, so it shows no bands.
fn dither(at: vec2f, c: vec4f) -> vec4f {
    let n = (fract(52.9829189 * fract(dot(at, vec2f(0.06711056, 0.00583715)))) - 0.5) / 255.0;
    let slope = clamp(2.27488 * pow(max(c.rgb / max(c.a, 1e-6), vec3f(0.0031308)), vec3f(7.0 / 12.0)), vec3f(1.0 / 12.92), vec3f(1.0));
    return vec4f(max(c.rgb + n * slope * c.a, vec3f(0.0)), c.a);
}
// A plain box's share of a strip pixel. A thin one, a rule, by its exact share; a wide one is whole from half a pixel on, so
// boxes that meet leave no pale seam.
fn share_of(at: vec2f, lo: vec2f, hi: vec2f) -> f32 {
    let px = 1.0 / u.scale;
    let s = clamp((min(at + 0.5 * px, hi) - max(at - 0.5 * px, lo)) / px, vec2f(0.0), vec2f(1.0));
    let k = select(min(s * 2.0, vec2f(1.0)), s, hi - lo < vec2f(4.0 * px));
    return k.x * k.y;
}

@fragment fn quad_fs(in: BoxOut) -> @location(0) vec4f {
    let q = quads[in.i];
    let fill = half4(q.fill);
    if ((q.flags & PLAIN) != 0u) {
        if (STRIP) { return fill * share_of(in.pt, q.rect.xy, q.rect.xy + q.rect.zw); }
        return fill;
    }
    if (q.clip.z > 0.0 && (any(in.pt < q.clip.xy) || any(in.pt > q.clip.xy + q.clip.zw))) { discard; }
    let half_size = q.rect.zw * 0.5;
    let p = in.pt - q.rect.xy - half_size;
    let second = half4(q.second);
    let sh = half4(q.shadow);
    if (q.kind == 5u) {  // a wash from one ink to another
        if (any(abs(p) > half_size)) { discard; }
        let t = (in.pt - q.rect.xy) / max(q.rect.zw, vec2f(1.0));
        return dither(in.pos.xy, mix(fill, second, clamp(select(t.x, t.y, sh.x > 0.5), 0.0, 1.0)));
    }
    let r4 = half4(q.radii);
    let side = select(r4.xw, r4.yz, p.x > 0.0);
    let r = min(select(side.x, side.y, p.y > 0.0), min(half_size.x, half_size.y));
    let d = outside(p, half_size, r);
    let whole = clamp(0.5 - d * u.scale, 0.0, 1.0);
    let thick = half4(q.border).x;
    var c = fill * whole;
    if (thick > 0.01) {
        let rim = second * (whole - clamp(0.5 - (d + thick) * u.scale, 0.0, 1.0));
        c = rim + fill * max(whole - rim.a, 0.0);
    }
    if (sh.w > 0.001 && c.a < 1.0) {
        let s = shade(p - vec2f(0.0, sh.y), half_size, r4.x, sh.x) * sh.w;
        c = dither(in.pos.xy, c + vec4f(0.0, 0.0, 0.0, s * (1.0 - c.a)));
    }
    return c;
}

// ---------- triangles ----------
struct TriOut { @builtin(position) pos: vec4f, @location(0) @interpolate(flat) ink: vec4f }
@vertex fn tri_vs(@builtin(vertex_index) v: u32, @builtin(instance_index) i: u32) -> TriOut {
    let t = tris[i];
    return TriOut(place(select(select(t.c, t.b, v == 1u), t.a, v == 0u)), half4(t.ink));
}
@fragment fn tri_fs(in: TriOut) -> @location(0) vec4f { return in.ink; }

// ---------- lines, curves and arcs ----------
@vertex fn stroke_vs(@builtin(vertex_index) v: u32, @builtin(instance_index) i: u32) -> BoxOut {
    let s = strokes[i];
    let pad = s.end.z + 2.0;
    var lo = min(min(s.ctrl.xy, s.end.xy), s.ctrl.zw) - pad;
    var hi = max(max(s.ctrl.xy, s.end.xy), s.ctrl.zw) + pad;
    if (s.info.w == 2u) { lo = s.ctrl.xy - s.end.x - pad; hi = s.ctrl.xy + s.end.x + pad; }
    let pt = mix(lo, hi, corner(v));
    return BoxOut(place(pt), pt, i);
}
fn on_ring(s: Stroke, angle: f32) -> vec2f { return s.ctrl.xy + s.end.x * vec2f(cos(angle), sin(angle)); }

@fragment fn stroke_fs(in: BoxOut) -> @location(0) vec4f {
    let s = strokes[in.i];
    let aa = 0.75 / max(u.scale, 1.0);
    let ring = s.info.w == 2u;
    var a = s.ctrl.xy;
    var b = s.end.xy;
    var t: f32;  // along it, 0 to 1
    var d: f32;
    if (ring) {
        let from_c = in.pt - s.ctrl.xy;
        t = fract((atan2(from_c.y, from_c.x) - s.ctrl.z) / 6.2831853) * 6.2831853 / (s.ctrl.w - s.ctrl.z);
        d = abs(length(from_c) - s.end.x);
        a = on_ring(s, s.ctrl.z);
        b = on_ring(s, s.ctrl.w);
    } else if (s.info.w == 1u) {  // a curve that leans on ctrl.zw: the nearest place on it, in five steps; its ends are round
        let by = s.ctrl.zw;
        t = 0.5;
        for (var i = 0; i < 5; i++) {
            let slope = 2.0 * mix(by - a, b - by, t);
            t = clamp(t - dot(mix(mix(a, by, t), mix(by, b, t), t) - in.pt, slope) / (dot(slope, slope) + 1e-5), 0.0, 1.0);
        }
        d = length(in.pt - mix(mix(a, by, t), mix(by, b, t), t));
    } else {
        t = dot(in.pt - a, b - a) / max(dot(b - a, b - a), 1e-8);
        d = length(in.pt - mix(a, b, clamp(t, 0.0, 1.0)));
    }
    if (t < 0.0 || t > 1.0) {
        if ((s.info.z & 1u) == 0u) { discard; }
        d = min(length(in.pt - a), length(in.pt - b));  // a round end
    }
    let period = half4(s.arc).w;
    if (period > 0.0) { d = length(vec2f((fract(t * s.end.w / period) - 0.5) * period, d)); }  // round dots
    return half4(s.ink) * clamp((s.end.z + 0.5 * aa - d) / aa, 0.0, 1.0);
}

// ---------- letters ----------
struct GlyphOut { @builtin(position) pos: vec4f, @location(0) uv: vec2f, @location(1) @interpolate(flat) ink: vec4f, @location(2) @interpolate(flat) tone: vec3f }
fn encode(l: f32) -> f32 { return select(1.055 * pow(max(l, 0.0031308), 1.0 / 2.4) - 0.055, l * 12.92, l <= 0.0031308); }
fn decode(c: f32) -> f32 { return select(pow(max(c + 0.055, 0.09545) / 1.055, 2.4), c / 12.92, c <= 0.04045); }

@vertex fn glyph_vs(@builtin(vertex_index) v: u32, @builtin(instance_index) i: u32) -> GlyphOut {
    let g = glyphs[i];
    let o = corner(v);
    let light = clamp(dot(g.ink.rgb / max(g.ink.a, 1e-6), vec3f(0.2126, 0.7152, 0.0722)), 0.0, 1.0);
    let shown = encode(light);
    return GlyphOut(place((g.pos + o * g.size * g.share) / u.cut), (g.at + o * g.size) / vec2f(textureDimensions(tex)), g.ink,
                    vec3f(light, shown, smoothstep(0.35, 0.65, shown)));
}
// Coverage blended as light looks thinner or fatter than the same blended as it's encoded, which is how the platforms set type:
// what it must be instead, over a ground this pale.
fn over_ground(a: f32, tone: vec3f, ground: f32) -> f32 {
    let g = decode(ground);
    if (abs(tone.x - g) < 0.02) { return a; }
    return clamp((decode(mix(ground, tone.y, a)) - g) / (tone.x - g), 0.0, 1.0);
}
@fragment fn glyph_fs(in: GlyphOut) -> @location(0) vec4f {
    var a: f32;
    if (STRIP) {  // the mean of the nine texels under it
        let e = 0.6666667 / vec2f(textureDimensions(tex));
        a = 0.25 * (textureSampleLevel(tex, linear, in.uv - e, 0.0).r + textureSampleLevel(tex, linear, in.uv + e, 0.0).r +
                    textureSampleLevel(tex, linear, in.uv + vec2f(e.x, -e.y), 0.0).r + textureSampleLevel(tex, linear, in.uv + vec2f(-e.x, e.y), 0.0).r);
    } else { a = textureSampleLevel(tex, linear, in.uv, 0.0).r; }
    if (a <= 0.002) { discard; }
    var k: f32;
    if (in.tone.z <= 0.0) { k = over_ground(a, in.tone, 0.94); }
    else if (in.tone.z >= 1.0) { k = over_ground(a, in.tone, 0.06); }
    else { k = mix(over_ground(a, in.tone, 0.94), over_ground(a, in.tone, 0.06), in.tone.z); }
    return in.ink * k;
}

// ---------- pictures ----------
struct PicOut { @builtin(position) pos: vec4f, @location(0) uv: vec2f, @location(1) @interpolate(flat) tint: vec4f }
@vertex fn picture_vs(@builtin(vertex_index) v: u32, @builtin(instance_index) i: u32) -> PicOut {
    let m = pictures[i];
    let o = corner(v);
    return PicOut(place(m.rect.xy + o * m.rect.zw), mix(m.uv.xy, m.uv.zw, o), half4(m.tint));
}
@fragment fn picture_fs(in: PicOut) -> @location(0) vec4f {
    let x = dpdx(in.uv) * 0.2222222;
    let y = dpdy(in.uv) * 0.2222222;
    var c: vec4f;
    if (STRIP) {
        c = 0.25 * (textureSampleLevel(tex, linear, in.uv - x - y, 0.0) + textureSampleLevel(tex, linear, in.uv + x - y, 0.0) +
                    textureSampleLevel(tex, linear, in.uv - x + y, 0.0) + textureSampleLevel(tex, linear, in.uv + x + y, 0.0));
    } else { c = textureSampleLevel(tex, linear, in.uv, 0.0); }
    return vec4f(c.rgb * c.a, c.a) * in.tint;
}

// ---------- soft edges and the glass ----------
// What lies beneath a soft edge is drawn once more into a strip at a third of the scale, which holds every edge's rows one under
// another, each in a slot. From it come `haze`, very wide and very small; `near`, wider the nearer the edge's outer end; and `edge`,
// the finished soft page: `near` melted into the ground and the haze, with the bars' shadow on it. So the screen's own pixels only look a
// colour up, and nothing reads the screen back. The strip is worked on as it is encoded: such a blur works on sRGB values, not light.
// A slot: `at` its first row and last, and how far a row is from the edge's outer end, z + w * v, in points; `widen` where its blur starts to
// grow, over how far, how wide it ends, the least; `places`, `ink` how what is beneath melts; `ground`, and how dark the bars' shadow
// is; `bars` the box round them, left, right, its top and foot from the screen's foot.
struct Slot { at: vec4f, widen: vec4f, places: vec4f, ink: vec4f, ground: vec4f, bars: vec4f }
struct Blur { along: vec2f, sigma: f32, tall: f32, slot: array<Slot, 8> }
struct BlurOut { @builtin(position) pos: vec4f, @location(0) uv: vec2f, @location(1) @interpolate(flat) ends: vec2f, @location(2) @interpolate(flat) end: u32 }

@vertex fn blur_vs(@builtin(vertex_index) v: u32, @builtin(instance_index) i: u32) -> BlurOut {
    let e = blur.slot[i].at.xy;
    let o = corner(v);
    let uv = vec2f(o.x, mix(e.x, e.y, o.y));
    return BlurOut(vec4f(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, 0.0, 1.0), uv, e, i);
}
fn tap(uv: vec2f, ends: vec2f) -> vec4f {
    let half_px = 0.5 / f32(textureDimensions(tex).y);
    return textureSampleLevel(tex, linear, vec2f(uv.x, clamp(uv.y, ends.x + half_px, ends.y - half_px)), 0.0);
}
// an eighth the size: the mean of the 64 texels under each, four at a tap
@fragment fn small_fs(in: BlurOut) -> @location(0) vec4f {
    let px = 1.0 / vec2f(textureDimensions(tex));
    var sum = vec4f(0.0);
    for (var y = -3; y < 4; y += 2) { for (var x = -3; x < 4; x += 2) { sum += tap(in.uv + vec2f(f32(x), f32(y)) * px, in.ends); } }
    return sum / 16.0;
}
@fragment fn haze_fs(in: BlurOut) -> @location(0) vec4f {
    let step = vec2f(1.0 / u.size.x, 1.0 / blur.tall) * blur.sigma * 0.65;
    var sum = vec4f(0.0);
    var all = 0.0;
    for (var y = -3; y < 4; y++) { for (var x = -3; x < 4; x++) {
        let o = vec2f(f32(x), f32(y));
        let w = exp(-0.211 * dot(o, o));
        sum += tap(in.uv + o * step, in.ends) * w;
        all += w;
    } }
    return sum / all;
}
fn from_end(in: BlurOut) -> f32 { return blur.slot[in.end].at.z + blur.slot[in.end].at.w * in.uv.y; }
// one direction of a Gaussian as wide as its row asks
fn widened(in: BlurOut) -> vec4f {
    var weigh = array<f32, 6>(0.200570, 0.177003, 0.121652, 0.065121, 0.027145, 0.008812);
    let k = blur.slot[in.end].widen;
    let whole = max(k.w, k.z * clamp((k.x - from_end(in)) / max(k.y, 1.0), 0.0, 1.0));
    let step = blur.along * sqrt(max(whole * whole - 0.25, 0.01)) * 0.5;  // the strip's own pixels are half a point of it already
    var sum = tap(in.uv, in.ends) * weigh[0];
    for (var i = 1; i < 6; i++) { sum += (tap(in.uv + step * f32(i), in.ends) + tap(in.uv - step * f32(i), in.ends)) * weigh[i]; }
    return sum;
}
@fragment fn blur_fs(in: BlurOut) -> @location(0) vec4f { return widened(in); }

struct MeltOut { @location(0) near: vec4f, @location(1) edge: vec4f }
// The second direction, and the finished edge. Of the blurred page's ink `ink.x` is left at `places.y` points from the edge's outer
// end and `ink.z` from `places.z` on out, in a haze of at most `ink.y`; from `places.x` on it is the page itself.
@fragment fn melt_fs(in: BlurOut) -> MeltOut {
    let near = widened(in).rgb;
    let t = from_end(in);
    let slot = blur.slot[in.end];
    let at = slot.places;
    let ink = slot.ink;
    let paper = slot.ground.rgb;
    let in_haze = 0.5 / f32(textureDimensions(haze).y);  // not past its own rows: another edge stands there
    let wide = textureSampleLevel(haze, linear, vec2f(in.uv.x, clamp(in.uv.y, in.ends.x + in_haze, in.ends.y - in_haze)), 0.0).rgb;
    let k = select(mix(ink.z, ink.x, clamp((t - at.z) / max(at.y - at.z, 1.0), 0.0, 1.0)), mix(ink.x, 1.0, smoothstep(at.y, at.x, t)), t > at.y);
    var c = paper + (near - paper) * k + (wide - paper) * ink.y * (1.0 - smoothstep(at.z, at.x, t));
    if (slot.ground.w > 0.0) {
        let half_size = vec2f(slot.bars.y - slot.bars.x, slot.bars.z - slot.bars.w) * 0.5;
        let d = outside(vec2f(in.uv.x * u.size.x - slot.bars.x, slot.bars.z - t) - half_size, half_size, min(24.0, min(half_size.x, half_size.y)));
        c -= slot.ground.w * (1.0 - smoothstep(-4.0, 16.0, d)) * mix(0.45, 1.0, smoothstep(-20.0, -4.0, d));  // lighter between the bars
    }
    return MeltOut(vec4f(near, 1.0), vec4f(clamp(c, vec3f(0.0), vec3f(1.0)), 1.0));
}

// A soft box's `clip`: its edge's outer end; the last row it may read, or the first as less than 0; and a height on the screen as a row.
fn strip_uv(pt: vec2f, slot: vec4f) -> vec2f {
    let v = slot.z + pt.y * slot.w;
    return vec2f(pt.x / u.size.x, select(max(v, -slot.y), min(v, slot.y), slot.y > 0.0));
}
fn light_of(c: vec3f) -> vec3f { return c * (c * (c * 0.305306011 + 0.682171111) + 0.012522878); }

// kind 6: the soft edge itself; shadow.x is 1 when its outer end is its foot. kind 7: a pane of glass; fill is its own colour over plain paper and `second` the paper, both
// encoded; radii its corners, then how much of the page shows in it, near and as haze, and its shade; shadow how much of the pane
// shows, its rim, and how dark a shadow it casts (draw.c reads that).
@fragment fn soft_fs(in: BoxOut) -> @location(0) vec4f {
    let q = quads[in.i];
    let r4 = half4(q.radii);
    let lit = half4(q.shadow);
    if (q.clip.y == 0.0) { discard; }  // it had no slot
    if (q.kind == 6u) {
        let cover = (1.0 - smoothstep(r4.w, r4.x, select(in.pt.y - q.clip.x, q.clip.x - in.pt.y, lit.x > 0.5))) * half4(q.border).w;
        return vec4f(textureSampleLevel(edge, linear, strip_uv(in.pt, q.clip), 0.0).rgb * cover, cover);
    }
    let half_size = q.rect.zw * 0.5;
    let p = in.pt - q.rect.xy - half_size;
    let r = min(r4.x, min(half_size.x, half_size.y));
    let d = outside(p, half_size, r);
    let paper = half4(q.second).rgb;
    let glass = half4(q.fill).rgb;
    var cov = 1.0;
    var line = 0.0;
    var gleam = 0.0;
    var at = in.pt;
    if (d > -12.0) {  // most of a pane is far from its edge, and has none of this
        cov = clamp(0.5 - d * u.scale, 0.0, 1.0);
        let c = max(abs(p) - half_size + r, vec2f(0.0)) * sign(p);
        let n = c / max(length(c), 1e-3);
        if (glass.g > 0.5) {
            line = clamp(0.5 + (0.36 - abs(d)) * u.scale, 0.0, 1.0) * (0.10 + smoothstep(0.45, 0.9, abs(n.x)) * (0.125 + 0.10 * n.y)) * lit.y;
            gleam = 0.9 * n.y * n.y * clamp(1.0 - abs(d + 0.85) * 1.8, 0.0, 1.0) * lit.y;
        } else {
            line = clamp(0.5 + (0.27 - abs(d)) * u.scale, 0.0, 1.0) * 0.84 * smoothstep(0.55, 0.95, abs(n.x)) * lit.y;
            gleam = abs(n.y * n.y * n.y) * (0.25 * clamp(1.0 + d / 1.25, 0.0, 1.0) + 0.06 * exp(min(d, 0.0) / 1.5)) * lit.y;
        }
        at -= n * exp(min(d, 0.0) / 3.0) * 4.0;  // the pane bends what is under its rim inward
    }
    if (max(cov, line) <= 0.002) { discard; }
    let uv = strip_uv(at, q.clip);
    let down = in.pt.y - q.rect.y;
    let dim = smoothstep(0.5, 8.0, down) * (1.0 - smoothstep(11.0, 24.0, down)) * r4.w;
    let page = glass + (textureSampleLevel(tex, linear, uv, 0.0).rgb - paper) * r4.y + (textureSampleLevel(haze, linear, uv, 0.0).rgb - paper) * r4.z - dim;
    let c = clamp(mix(page, vec3f(1.0), gleam), vec3f(0.0), vec3f(1.0));
    return vec4f(light_of(c * (1.0 - line)) * cov, cov + line * (1.0 - cov)) * lit.x;
}
