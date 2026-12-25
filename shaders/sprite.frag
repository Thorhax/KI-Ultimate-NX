#version 460
// Made by tools in build.sh from the game's own js/render/gl.js: same maths, uniforms in one block (gfx.h GfxUniforms).
layout(location=0) in vec2 vUV; layout(location=1) in vec4 vTint; layout(location=2) in vec4 vFlash;
layout(location=0) out vec4 o;
layout(binding=0) uniform sampler2D uTex;
layout(binding=1) uniform sampler2D uRampTex;
layout(std140, binding=0) uniform U {
  vec4 uSampleBounds, uOrRect, uHeat; vec2 uHeatBounds, uView, uTexel; float uSigma, uIndexDiv;
  float uMetalTime; int uRamp, uRampFade, uIndexAlpha;
  int uFilter, uPulsePixel, uOrMask, uArt;
  ivec2 uAppearance; int uRecolorN, uPad;
  vec4 uRecolor[16];
};

  // Palette Studio: the first swap that takes the colour recolours it. Hue swaps (a.w 1): the hue band (and saturation
  // floor) moves to the new hue, keeping its spread around the band; saturation / brightness scaled. Grey swaps (a.w 2):
  // pixels below a saturation ceiling within a brightness range become the new hue at a set saturation, brightness
  // scaled. Same maths as KICustomization.recolourPixel.
  vec3 hsvOf(vec3 c){float mx=max(c.r,max(c.g,c.b)),mn=min(c.r,min(c.g,c.b)),d=mx-mn,h=0.0;
    if(d>1e-6)h=mx==c.r?mod((c.g-c.b)/d+6.0,6.0):mx==c.g?(c.b-c.r)/d+2.0:(c.r-c.g)/d+4.0;
    return vec3(h/6.0,mx>0.0?d/mx:0.0,mx);}
  vec3 rgbOf(vec3 c){vec3 k=clamp(abs(mod(fract(c.x)*6.0+vec3(0.0,4.0,2.0),6.0)-3.0)-1.0,0.0,1.0);return c.z*mix(vec3(1.0),k,c.y);}
  vec3 recolour(vec3 q){vec3 c=hsvOf(q);
    for(int i=0;i<8;i++){if(i>=uRecolorN)break;vec4 a=uRecolor[i*2],b=uRecolor[i*2+1];
      if(a.w>1.5){float g=smoothstep(a.x-.03,a.x,c.z)*(1.0-smoothstep(a.y,a.y+.03,c.z))*(1.0-smoothstep(a.z-.02,a.z+.06,c.y));
        if(g<=0.0)continue;return mix(q,rgbOf(vec3(b.x,b.y,min(1.0,c.z*b.z))),g);}
      float d=c.x-a.x;d-=floor(d+.5);float w=(1.0-smoothstep(a.y,a.y+.04,abs(d)))*smoothstep(a.z-.06,a.z+.02,c.y);
      if(w<=0.0)continue;return mix(q,rgbOf(vec3(b.x+d,min(1.0,c.y*b.y),min(1.0,c.z*b.z))),w);}
    return q;}
  // Transform source texels before filtering to keep red fabric out of the gold trim.
  vec4 outfit(vec4 c) {
    if (c.a <= 0.0) return c;
    vec3 q=c.rgb/c.a;
    if (uAppearance.x == 5) {
      float cloth=smoothstep(.015,.08,min(q.r,q.b)-q.g);
      q=mix(q,min(vec3(1.0),vec3(q.g*.7+.025,q.r*.85+.025,q.b*1.12+.025)),cloth);
    }
    if (uAppearance.x == 6) {
      float cloth=smoothstep(.008,.05,min(q.r,q.b)-q.g);
      q=mix(q,vec3(q.g*.8,q.b*.95,q.r*.6),cloth);
    }
    if (uAppearance.x == 7) {
      float cloth=smoothstep(.06,.2,q.b-max(q.r,q.g));
      q=mix(q,vec3(q.r,q.b*.9,q.g*.65),cloth);
    }
    return vec4(q*c.a,c.a);
  }
  vec4 indexed(ivec2 p) {
    ivec2 size = textureSize(uTex, 0);
    vec4 s = texelFetch(uTex, clamp(p, ivec2(0), size-1), 0);
    int index = int(round(s.r * 255.0 / uIndexDiv)) + 31 - uRampFade;
    float alpha = uIndexAlpha == 1 ? s.g : s.a;
    return vec4(texelFetch(uRampTex, ivec2(index, uRamp), 0).rgb * alpha, alpha);
  }
  vec4 outfitTexel(ivec2 p) {
    ivec2 size=textureSize(uTex,0);
    return outfit(uRamp < 0 ? texelFetch(uTex,clamp(p,ivec2(0),size-1),0) : indexed(p));
  }
  vec4 sprite(vec2 uv) {
    if (uAppearance.x >= 5 && uAppearance.x <= 7) {
      vec2 p=clamp(uv,uSampleBounds.xy,uSampleBounds.zw)*vec2(textureSize(uTex,0))-0.5;
      ivec2 i=ivec2(floor(p));
      vec2 f=fract(p);
      return mix(mix(outfitTexel(i),outfitTexel(i+ivec2(1,0)),f.x),
        mix(outfitTexel(i+ivec2(0,1)),outfitTexel(i+ivec2(1,1)),f.x),f.y);
    }
    // flash.b -2 / -3 (the port's gl.js quadMix_): the batch's second texture, on unit 1
    if (uRamp < 0) return vFlash.b < -1.5 ? texture(uRampTex, clamp(uv,uSampleBounds.xy,uSampleBounds.zw)) : texture(uTex, clamp(uv,uSampleBounds.xy,uSampleBounds.zw));
    // Interpolate colours after palette lookup; interpolating indices invents ramp entries.
    vec2 p = uv * vec2(textureSize(uTex, 0)) - 0.5, f = fract(p);
    ivec2 i = ivec2(floor(p));
    return mix(mix(indexed(i), indexed(i+ivec2(1,0)), f.x),
      mix(indexed(i+ivec2(0,1)), indexed(i+ivec2(1,1)), f.x), f.y);
  }
  vec4 bilateral(vec2 uv, float rad) {
    vec4 c0 = sprite(uv), sum = vec4(0.0); float ws = 0.0;
    for (int y = -1; y <= 1; y++) for (int x = -1; x <= 1; x++) {      // 3x3 taps spread 1.5 texels: cheap
      vec2 d = vec2(float(x), float(y)) * 1.5;
      vec4 s = sprite(uv + d * uTexel * rad);
      vec3 dc = s.rgb - c0.rgb; float da = s.a - c0.a;
      float w = exp(-dot(d, d) / 4.5) * exp(-(dot(dc, dc) + da * da) / (2.0 * uSigma * uSigma));
      sum += s * w; ws += w;
    }
    return sum / ws;
  }
  void main() {
    if (uHeat.y > 0.0) {
      // Refract the already-drawn background horizontally; actors and HUD follow this pass.
      float row = (1.0-vUV.y)*uView.y;
      float height = clamp((row-uHeat.z)/uHeat.w,0.0,1.0);
      float wave = sin(row*.055-uHeat.x*1.7) + .45*sin(row*.113+uHeat.x);
      vec2 uv = vec2(clamp(vUV.x+wave*uHeat.y*(.2+.8*height)/uView.x,uHeatBounds.x,uHeatBounds.y),vUV.y);
      o = texture(uTex,uv); return;
    }
    if (uOrMask != 0) {
      vec4 base = texture(uTex, vUV);
      vec2 uv = (vec2(vUV.x, 1.0-vUV.y)*uView-uOrRect.xy)/uOrRect.zw;
      ivec2 size = textureSize(uRampTex, 0), at = clamp(ivec2(floor(uv*vec2(size))), ivec2(0), size-1);
      ivec3 mask = ivec3(round(texelFetch(uRampTex, at, 0).rgb*31.0));
      if (all(equal(mask, ivec3(0)))) { o=base; return; }
      ivec3 source = ivec3(round(base.rgb*31.0));
      vec3 masked = vec3(source | mask)/31.0;
      o=vec4(uArt != 0 ? vec3(dot(masked, vec3(.299,.587,.114))) : masked, 1.0); return;
    }
    if (uPulsePixel >= 0) {
      ivec3 q = ivec3(round(texture(uTex, vUV).rgb * 31.0));
      int source = q.r | (q.g << 5) | (q.b << 10);
      if (uArt != 0) {
        vec3 colour = vec3(uPulsePixel & 31, (uPulsePixel >> 5) & 31, (uPulsePixel >> 10) & 31)/31.0;
        o = vec4(min(vec3(1.0), vec3(q)/31.0 + dot(colour, vec3(.299,.587,.114))), 1.0);
        return;
      }
      int sum = source + uPulsePixel;
      int carry = (source ^ uPulsePixel ^ sum) & 33824;
      int pixel = sum | (carry - (carry >> 5));
      o = vec4(vec3(pixel & 31, (pixel >> 5) & 31, (pixel >> 10) & 31) / 31.0, 1.0);
      return;
    }
    vec4 c;
    if (uFilter == 1) c = bilateral(vUV, 1.0);
    else if (uFilter == 2) c = mix(bilateral(vUV, 1.5), (sprite(vUV + vec2(uTexel.x, 0.0)) + sprite(vUV - vec2(uTexel.x, 0.0)) +
      sprite(vUV + vec2(0.0, uTexel.y)) + sprite(vUV - vec2(0.0, uTexel.y))) * 0.25, 0.35);
    else if (uFilter == 3) {
      // Smooth premultiplied colour and alpha across the output pixel footprint.
      vec2 d = max(uTexel * 1.25, fwidth(vUV) * 0.85);
      vec4 avg = sprite(vUV) * 4.0;
      avg += (sprite(vUV+vec2(d.x,0.0))+sprite(vUV-vec2(d.x,0.0)) + sprite(vUV+vec2(0.0,d.y))+sprite(vUV-vec2(0.0,d.y))) * 2.0;
      avg += sprite(vUV+d)+sprite(vUV-d)+sprite(vUV+vec2(d.x,-d.y))+sprite(vUV+vec2(-d.x,d.y));
      c = mix(bilateral(vUV,1.0),avg / 16.0,0.85);
    }
    else c = sprite(vUV);                        // premultiplied
    // flash.r < 0: greyscale (KI1 Spinal's morph draws the opponent through the grey palette 67)
    vec3 base = vFlash.r < -0.5 && vFlash.r > -1.5 ? vec3(dot(c.rgb, vec3(0.299, 0.587, 0.114))) : c.rgb;
    // Ultimate cosmetic palette maps. Operate on unpremultiplied sprite
    // colours, then restore alpha; source palettes/ramp lookup happen first.
    if (c.a > 0.0 && (uAppearance.x != 0 || uAppearance.y != 0)) {
      vec3 q = base / c.a; vec3 sourceColour=q;
      float l = clamp(dot(q, vec3(.299,.587,.114)), 0.0, 1.0);
      if (uAppearance.x == 1 || uAppearance.x == 2) {
        // Preserve the opaque shaded body, with most reflection at the silhouette
        // and hard changes in the source shading. Broad moving bands cross the metal.
        vec2 d = uTexel*2.0;
        vec4 a = sprite(vUV-vec2(d.x,0)), b = sprite(vUV+vec2(d.x,0));
        vec4 c0 = sprite(vUV-vec2(0,d.y)), e = sprite(vUV+vec2(0,d.y));
        vec3 lum = vec3(.299,.587,.114);
        vec2 slope = vec2(dot(b.rgb/max(b.a,.001)-a.rgb/max(a.a,.001),lum),
                          dot(e.rgb/max(e.a,.001)-c0.rgb/max(c0.a,.001),lum));
        float rim = 1.0-min(min(a.a,b.a),min(c0.a,e.a));
        float edge = clamp(rim*.9+length(slope)*1.3,0.0,1.0);
        float band = vUV.y*8.0+vUV.x*2.3+l*.5-uMetalTime*.014;
        float sweep = pow(.5+.5*sin(band),16.0);
        float metal = clamp(.12+.45*l+.33*edge,0.0,1.0);
        metal = mix(metal,.94+.06*l,sweep*.94);
        q = uAppearance.x == 1 ? vec3(metal) : metal*vec3(1.0,.75,.24);
      }
      if (uAppearance.x == 3 && sourceColour.g > sourceColour.r*.9 && sourceColour.g > sourceColour.b*1.4) {
        // SNES v1.1 ROM file offset 0x2369, CGRAM 9 in
        // logs/ppu/eyedol_mirror_match.cgram. Resample its skin ramp over
        // the arcade olive costume's shading; this is a palette adaptation.
        const vec3 green[7] = vec3[7](vec3(0,0,0),vec3(0,3,0),vec3(5,9,3),vec3(8,14,6),vec3(13,19,9),vec3(16,22,11),vec3(18,24,13));
        float ramp = clamp(l*8.0,0.0,6.0); int slot = min(5,int(floor(ramp)));
        q = mix(green[slot],green[slot+1],ramp-float(slot))/31.0;
      }
      if (uAppearance.x == 4) {
        // Ultimate Ladder rival projectiles: the shot's own shading on a green ramp; the brightest cores stay near white.
        q = vec3(l*.42, min(1.0, l*1.3+.06), l*.3);
        q = mix(q, vec3(.86,1.0,.84), smoothstep(.78,1.0,l)*.7);
      }
      if (uAppearance.y == 1) q = 1.0-q;
      if (uAppearance.y == 4) {
        // Toxic shadow (Ultimate Ladder boss Eyedol): the body's shading on a glowing green ramp, the brightest cores near white.
        q = vec3(l*.30, min(1.0, l*1.55+.10), l*.22);
        q = mix(q, vec3(.82,1.0,.78), smoothstep(.72,1.0,l)*.6);
      }
      if (uAppearance.y == 5) {
        // its aura: the baked purple shadow-aura atlas re-lit green from its own brightness
        q = vec3(.22,1.0,.30) * max(q.r, max(q.g, q.b));
      }
      if (uAppearance.y == 3) {
        // Ultimate Ladder boss stages (toneRect / forceTone): the stage art, not inverted, contrast pushed hard onto a
        // purple / green scale: shadows near black, the dark bulk deep purple, highlights and light sources toxic green,
        // so the cyan Rift Storm reads on top.
        float v = dot(q, vec3(.299,.587,.114)), t = clamp((v-.3)*2.6+.5, 0.0, 1.0);
        vec3 tone = t < .5 ? mix(vec3(.02,0.0,.05), vec3(.33,.05,.53), t*2.0) : mix(vec3(.33,.05,.53), vec3(.35,.95,.30), smoothstep(.5,1.0,t));
        q = clamp(mix(tone, q*tone*1.6, .15), 0.0, 1.0);
      }
      if (uAppearance.y == 2) {
        // Warm source skin tones become purple; clothing stays charcoal.
        float skin = smoothstep(.015,.12,sourceColour.r-sourceColour.b) * smoothstep(-.02,.1,sourceColour.r-sourceColour.g);
        q = mix(vec3(l*.28),vec3(.48,.12,.68)*(.25+.75*l),skin);
      }
      base = q*c.a;
    }
    if (uRecolorN > 0 && c.a > 0.0) base = recolour(base / c.a) * c.a;
    // flash.r < -1.5: Finisher editor "Iced over" (native-launch.js frost): flash.g is the frost front, the fraction of
    // the sprite from its bottom edge that is ice. Shading maps onto a deep-blue to white ice ramp, with a bright rim
    // at the front while it climbs.
    if (vFlash.r < -1.5 && c.a > 0.0) {
      float l = clamp(dot(base / c.a, vec3(.299,.587,.114)), 0.0, 1.0), up = 1.0 - vUV.y, front = vFlash.g * 1.08;
      float frozen = 1.0 - smoothstep(front - .06, front, up);
      vec3 ice = mix(vec3(.13,.22,.36), vec3(.84,.93,1.0), smoothstep(.0, .5, l)) + vec3(.16,.14,.1) * pow(l, 2.5);
      float rim = vFlash.g < 1.0 ? (1.0 - smoothstep(0.0, .05, abs(up - front + .03))) * .6 : 0.0;
      base = mix(base, (min(ice, 1.0) + rim) * c.a, frozen);
    }
    vec3 rgb = mix(base * vTint.rgb, max(vFlash.rgb, 0.0) * c.a, vFlash.a);
    // Only red pixels sourced from the blood effect retain their colour.
    if (uArt != 0 && !(uArt == 2 && rgb.r > rgb.g * 1.25 && rgb.r > rgb.b * 1.25))
      rgb = vec3(dot(rgb, vec3(.299,.587,.114)));
    o = vec4(rgb, c.a) * vTint.a;
    // flash.b -1 / -3 (quadMix_): an added quad in a laid-over batch, alpha 0: ONE, ONE_MINUS_SRC_ALPHA adds it as ONE, ONE would
    if ((vFlash.b < -0.5 && vFlash.b > -1.5) || vFlash.b < -2.5) o.a = 0.0;
  }