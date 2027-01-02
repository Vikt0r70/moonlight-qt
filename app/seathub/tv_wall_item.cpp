// The RentaPC TV wall as a Qt Quick item.
//
// Made by RentaPC's owner. This item draws the same wall as the website's tv-wall.js
// on a worker thread with its own OpenGL 3.3
// core context and an offscreen surface, and hands finished pictures to the scene graph as
// premultiplied RGBA images. Everything here is QtGui and QtQuick; no new Qt module.

#include "seathub/tv_wall_item.h"

#include "seathub/seathub_version.h"

#include <QDebug>
#include <QElapsedTimer>
#include <QHoverEvent>
#include <QMouseEvent>
#include <QMutexLocker>
#include <QOffscreenSurface>
#include <QOpenGLContext>
#include <QOpenGLExtraFunctions>
#include <QQuickWindow>
#include <QSettings>
#include <QSGSimpleTextureNode>
#include <QSurfaceFormat>
#include <QThread>
#include <QTimer>

#include <cmath>
#include <cstring>
#include <vector>

// Shaders from the website's tv-wall.js, word for word; first line is
// #version 330 core. COMP_FS ends with the radial edge fade the wall needs.
//
// The hash function h21 in these shaders is from "Hash without Sine"
// (https://www.shadertoy.com/view/4djSRW):
//
// MIT License. Copyright (c) 2014 David Hoskins.
// Permission is hereby granted, free of charge, to any person obtaining a copy of this software
// and associated documentation files (the "Software"), to deal in the Software without
// restriction, including without limitation the rights to use, copy, modify, merge, publish,
// distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the
// Software is furnished to do so, subject to the following conditions:
// The above copyright notice and this permission notice shall be included in all copies or
// substantial portions of the Software.
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING
// BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND
// NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
// DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
namespace {
const char* const kPTS_VS = R"GLSL(#version 330 core
precision highp float;
precision highp sampler2D;
layout(location=0) in vec3 a_pos;
layout(location=1) in vec4 a_meta;
layout(location=2) in float a_rand;
uniform sampler2D u_tv;
uniform mat4 u_proj, u_view;
uniform float u_staticRate, u_tempo;
uniform float u_time, u_focalPx, u_glow, u_field, u_ptr, u_exposure, u_broadcast, u_lift, u_aspect, u_near, u_depth, u_fadeMin, u_nearFade, u_dotScreen, u_snap;
uniform int u_style, u_motion;
uniform vec2 u_mouse, u_cell;
uniform vec3 u_lo, u_mid, u_hi, u_tint;
out vec3 v_col;
out vec4 v_sh;
out vec2 v_rot;
const float PI = 3.14159265;
vec3 qrot(vec4 q, vec3 v){ return v + 2.0*cross(q.xyz, cross(q.xyz, v) + q.w*v); }
float h21(vec2 p){ vec3 p3 = fract(vec3(p.xyx)*0.1031); p3 += dot(p3, p3.yzx+33.33); return fract((p3.x+p3.y)*p3.z); }
float luma(vec3 c){ return dot(c, vec3(0.299,0.587,0.114)); }
vec3 ramp(float l){ l = clamp(l,0.0,1.0); return l < 0.5 ? mix(u_lo, u_mid, l*2.0) : mix(u_mid, u_hi, (l-0.5)*2.0); }
float bayer(vec2 id){
  int m[16] = int[16](0,8,2,10,12,4,14,6,3,11,1,9,15,7,13,5);
  int x = int(mod(id.x, 4.0)), y = int(mod(id.y, 4.0));
  return (float(m[y*4 + x]) + 0.5)/16.0;
}

vec4 chStatic(vec2 uv, float t, float seed){
  float fr = floor(t*u_staticRate);
  float n = h21(uv*vec2(613.0,457.0) + vec2(fr*1.37 + seed*91.0, fr*0.71));
  n = pow(n, 1.6);
  float band = smoothstep(0.14, 0.0, abs(fract(uv.y*0.7 - t*0.23 + seed) - 0.5));
  float l = clamp(n*0.95 + band*0.3, 0.0, 1.0);
  return vec4(vec3(l), l);
}
vec4 chBars(vec2 uv, float t, float seed){
  vec3 bars[7] = vec3[7](vec3(.78), vec3(.78,.78,0.), vec3(0.,.78,.78), vec3(0.,.78,0.), vec3(.78,0.,.78), vec3(.78,0.,0.), vec3(0.,0.,.78));
  float tear = step(0.975, h21(vec2(floor(t*5.0), seed*13.0))) * 0.05 * sin(uv.y*31.0 + t*20.0);
  float x = clamp(uv.x + tear, 0.0, 0.999);
  int i = int(floor(x*7.0));
  vec3 c = bars[i];
  float lp = 0.3 + 0.7*(1.0 - float(i)/6.0);
  if (uv.y < 0.33 && uv.y > 0.24) { bool on = (i % 2) == 0; c = on ? bars[6-i] : vec3(0.02); lp = on ? 0.3 + 0.7*(float(i)/6.0) : 0.04; }
  else if (uv.y <= 0.24) { c = x < 0.18 ? vec3(0.0,0.13,0.3) : x < 0.36 ? vec3(.95) : x < 0.54 ? vec3(.2,0.,.42) : vec3(0.03); lp = x < 0.18 ? 0.18 : x < 0.36 ? 0.95 : x < 0.54 ? 0.22 : 0.03; }
  return vec4(c, lp);
}
vec4 chSignal(vec2 uv, float t, float seed){
  vec2 p = (uv-0.5)*vec2(1.333,1.0);
  float r = length(p);
  float lw = u_cell.x*0.75;
  float rings = pow(0.5+0.5*cos(r*38.0 - t*3.5), 10.0) * smoothstep(0.5, 0.05, r);
  float cr = max(smoothstep(lw,0.0,abs(p.x)), smoothstep(lw,0.0,abs(p.y))) * step(r, 0.44);
  float circle = smoothstep(lw, 0.0, abs(r - 0.37));
  float corner = step(0.58, abs(p.x)) * step(0.36, abs(p.y)) * 0.35;
  float l = clamp(0.05 + rings*0.7 + cr*0.85 + circle*0.95 + corner, 0.0, 1.0);
  return vec4(mix(vec3(0.04,0.06,0.12), vec3(0.85,0.95,1.0), l), l);
}
vec4 chHills(vec2 uv, float t, float seed){
  float x = uv.x + t*0.025 + seed;
  float back = 0.47 + 0.06*sin(x*8.0) + 0.03*sin(x*21.0 + 1.7);
  float front = 0.15 + 0.17*pow(abs(sin(x*PI*3.5)), 0.8);
  vec2 sp = (uv - vec2(0.66, 0.66))*vec2(1.333,1.0);
  float sun = smoothstep(0.19, 0.16, length(sp));
  if (uv.y < 0.66) sun *= step(0.42, fract((0.66 - uv.y)*11.0 - t*0.35));
  float l; vec3 c;
  if (uv.y < front) { float e = smoothstep(u_cell.y*1.6, 0.0, front-uv.y); l = 0.16 + 0.75*e; c = mix(vec3(0.03,0.16,0.10), vec3(0.55,1.0,0.65), e); }
  else if (uv.y < back) { float e = smoothstep(u_cell.y*1.6, 0.0, back-uv.y); l = 0.08 + 0.45*e; c = mix(vec3(0.07,0.07,0.20), vec3(0.55,0.42,0.95), e); }
  else { float sky = 0.05 + 0.22*(1.0-uv.y); l = max(sky, sun*0.98); c = mix(mix(vec3(0.95,0.32,0.25), vec3(0.12,0.10,0.32), uv.y)*0.8, vec3(1.0,0.86,0.35), sun); }
  return vec4(c, l);
}
vec4 chWave(vec2 uv, float t, float seed){
  float amp = 0.25 + 0.08*sin(t*0.7 + seed*6.0);
  float y = 0.5 + amp*sin(uv.x*PI*4.0 + t*3.0 + seed*10.0)*(0.75 + 0.25*sin(uv.x*PI*9.0 - t*1.3));
  float line = exp(-pow((uv.y-y)/(u_cell.y*1.15), 2.0));
  float gx = abs(fract(uv.x*8.0)-0.5), gy = abs(fract(uv.y*6.0)-0.5);
  float grid = (gx > 0.5 - u_cell.x*4.0*1.1 || gy > 0.5 - u_cell.y*3.0*1.1) ? 0.13 : 0.025;
  float l = max(grid, line);
  return vec4(mix(vec3(0.03,0.25,0.18), vec3(0.6,1.0,0.8), l), l);
}
vec4 chRadar(vec2 uv, float t, float seed){
  vec2 p = (uv-0.5)*vec2(1.333,1.0);
  float r = length(p);
  float a = atan(p.y, p.x)/(2.0*PI) + 0.5;
  float sw = fract(a + t*0.21 + seed);
  float inside = step(r, 0.47);
  float trail = pow(sw, 9.0) * inside;
  float d = abs(r - floor(r/0.155 + 0.5)*0.155);
  float ring = smoothstep(u_cell.x*0.8, 0.0, d) * inside * 0.22;
  float blip = 0.0;
  for (int k = 0; k < 3; k++) { vec2 b = (vec2(h21(vec2(seed*7.0, float(k))), h21(vec2(float(k), seed*3.0))) - 0.5)*0.62; blip += smoothstep(u_cell.x*1.6, 0.0, length(p-b)) * pow(sw, 2.0); }
  float l = clamp(0.035 + trail*0.9 + ring + blip, 0.0, 1.0);
  return vec4(mix(vec3(0.02,0.10,0.05), vec3(0.5,1.0,0.6), l), l);
}
vec4 channel(int ci, vec2 uv, float t, float seed){
  if (ci == 0) return chStatic(uv,t,seed);
  if (ci == 1) return chBars(uv,t,seed);
  if (ci == 2) return chSignal(uv,t,seed);
  if (ci == 3) return chHills(uv,t,seed);
  if (ci == 4) return chWave(uv,t,seed);
  return chRadar(uv,t,seed);
}

void main(){
  float kind = a_meta.y;
  vec3 world; vec3 col; float bright; float worldSize; float vis = 1.0;
  vec3 nW = vec3(0.0, 0.0, 1.0); bool screen = false; float hov = 0.0; float seed = a_rand;
  float shape = u_style == 0 ? 0.0 : 1.0; float glyph = 0.0;
  float pad = u_style == 0 ? 1.0 + u_glow*1.7 : 1.0;
  float sc = 1.0; vec4 q = vec4(0.0, 0.0, 0.0, 1.0);
  bool grid = false;
  if (kind < 1.5) {
    int idx = int(a_meta.x + 0.5);
    vec4 r0 = texelFetch(u_tv, ivec2(idx,0), 0);
    q = texelFetch(u_tv, ivec2(idx,1), 0);
    vec4 r2 = texelFetch(u_tv, ivec2(idx,2), 0);
    vec4 r3 = texelFetch(u_tv, ivec2(idx,3), 0);
    hov = r2.y; seed = r2.z; float power = r2.w; float tune = r3.x;
    vec3 p = a_pos;
    if (u_motion == 4) {
      float tt = floor(u_time*9.0);
      float band = floor((p.y + 0.7)*9.0);
      float on = step(0.8, h21(vec2(tt*0.37 + seed*17.0, band*1.7)));
      p.x += (h21(vec2(band + seed*31.0, tt)) - 0.5)*0.3*on;
    }
    if (kind < 0.5) {
      screen = true;
      vec2 uv = a_meta.zw;
      float coarse = u_style == 3 ? 2.0 : 1.0;
      vec2 id = floor(uv/u_cell);
      vec2 uvS = (floor(id/coarse)*coarse + 0.5*coarse)*u_cell;
      bool hide = coarse > 1.5 && (mod(id.x, 2.0) > 0.5 || mod(id.y, 2.0) > 0.5);
      p.xy += (uvS - uv)*vec2(1.0, 0.75)*u_snap;
      vec2 suv = clamp(mix(uv, uvS, u_snap), 0.001, 0.999);
      vec2 c = suv - 0.5;
      p.z += 0.055*(1.0 - 2.0*dot(c,c));
      float t = u_time*u_tempo + seed*37.0;
      vec4 cc = channel(int(r2.x + 0.5), suv, t, seed);
      if (tune > 0.001) cc = mix(cc, chStatic(suv, u_time*1.7, seed), tune);
      float row = floor(suv.y / u_cell.y);
      float scan = mod(row, 2.0) < 0.5 ? 1.0 : 0.8;
      float hum = 0.9 + 0.1*sin((suv.y + u_time*0.12 + seed)*6.2831);
      vec2 cv = c*2.0;
      float vign = 1.0 - 0.2*(cv.x*cv.x + cv.y*cv.y);
      float post = scan*hum*vign;
      float l = cc.a*post;
      float pw = clamp(power, 0.0, 1.0);
      float vy = smoothstep(0.0, 1.0, (pw - 0.3)/0.7);
      float vx = smoothstep(0.0, 1.0, pw/0.3);
      float openY = mix(u_cell.y*0.75*coarse, 0.52, vy);
      float openX = 0.52*vx;
      float mask = step(abs(suv.y-0.5), openY) * step(abs(suv.x-0.5), openX);
      l = mask * mix(1.15, l, vy);
      l = max(l, (0.085 + 0.17*hov)*mask*vy);
      l *= 1.0 + hov*0.4;
      vec3 bc = mix(vec3(1.0), cc.rgb*post*1.15, vy) * mask * (1.0 + hov*0.5);
      vec3 hue = bc/max(max(bc.r, max(bc.g, bc.b)), 0.08);
      float lc = clamp(l, 0.0, 1.2);
      float cw = u_cell.x*coarse;
      col = mix(ramp(l), bc, u_broadcast);
      if (u_style == 0) {
        bright = 0.16 + 1.55*lc; worldSize = u_dotScreen*(0.5 + 0.62*lc);
      } else if (u_style == 1) {
        col = mix(ramp(0.74), hue, u_broadcast);
        bright = 0.95; worldSize = l < 0.04 ? 0.0 : cw*1.3*sqrt(min(lc, 1.0)); shape = 1.0; grid = true;
      } else if (u_style == 2) {
        bright = 0.05 + 1.25*lc; worldSize = cw; pad = 1.42; shape = 2.0; grid = true;
      } else if (u_style == 3) {
        col = mix(ramp(0.3 + 0.7*l), hue, u_broadcast);
        bright = 0.42 + 1.1*lc; glyph = floor(clamp(l, 0.0, 0.999)*10.0);
        worldSize = l < 0.05 ? 0.0 : cw*1.3; shape = 3.0; grid = true;
      } else if (u_style == 4) {
        bright = 0.08 + 1.35*lc; worldSize = cw; pad = 1.42; shape = 4.0; grid = true;
      } else if (u_style == 5) {
        bright = (0.1 + 1.4*lc)*2.1; worldSize = cw; pad = 1.42; shape = 5.0; grid = true;
      } else if (u_style == 6) {
        bright = 0.2 + 1.3*lc; worldSize = u_dotScreen*(0.8 + 1.15*lc); shape = 6.0;
      } else if (u_style == 7) {
        bright = 0.18 + 1.45*lc; worldSize = cw*(0.42 + 0.72*min(lc, 1.0)); shape = 7.0;
      } else {
        float on = step(bayer(id), pow(min(lc, 1.0), 0.85));
        col = mix(ramp(0.82), hue, u_broadcast);
        bright = on; worldSize = cw*on; pad = 1.42; shape = 8.0; grid = true;
      }
      if (hide) worldSize = 0.0;
    } else {
      float part = a_meta.w;
      float l = (part > 1.5 ? 0.26 : 0.36) + hov*0.3;
      col = mix(ramp(0.32), vec3(0.75), 0.25*u_broadcast);
      bright = u_style == 0 ? l : l*1.35;
      worldSize = part > 1.5 ? 0.017 : 0.021;
    }
    float lift = hov*u_lift;
    p.z += lift*0.22;
    sc = r0.w*(1.0 + lift*0.05);
    world = qrot(q, p*sc) + r0.xyz;
    nW = qrot(q, vec3(0.0,0.0,1.0));
    worldSize *= sc;
    if (u_motion == 3) {
      float ph = (world.x*0.45 + world.y*0.8 + world.z*0.3)*0.8 - u_time*1.5;
      float pulse = pow(0.5 + 0.5*sin(ph), 8.0);
      world += nW*pulse*0.2*sc;
      bright *= 0.6 + 1.0*pulse;
    }
  } else {
    world = a_pos + 0.3*vec3(sin(u_time*0.13 + a_rand*40.0), cos(u_time*0.11 + a_rand*23.0), sin(u_time*0.09 + a_rand*11.0));
    col = ramp(0.25 + 0.4*a_rand);
    bright = 0.1 + 0.32*a_rand*a_rand + 0.12*sin(u_time*0.8 + a_rand*60.0);
    worldSize = 0.02 + 0.02*a_rand;
  }
  if (u_motion == 1) {
    float tw = pow(0.5 + 0.5*sin(u_time*(2.5 + a_rand*8.0) + a_rand*431.0), 4.0);
    bright *= 0.45 + 1.2*tw;
    world += 0.012*vec3(sin(u_time*5.0 + a_rand*91.0), cos(u_time*4.3 + a_rand*57.0), sin(u_time*3.7 + a_rand*23.0));
  } else if (u_motion == 2) {
    vec3 f = vec3(sin(world.y*1.3 + u_time*0.8) + sin(world.z*2.1 - u_time*0.5),
                  sin(world.z*1.1 + u_time*0.6) + sin(world.x*1.7 + u_time*0.9),
                  sin(world.x*1.2 - u_time*0.7) + sin(world.y*1.9 + u_time*0.4));
    world += f*0.055*(0.25 + 1.5*a_rand);
  }
  vec4 vp = u_view*vec4(world, 1.0);
  float facing = 1.0;
  if (kind < 1.5) {
    vec3 nV = mat3(u_view)*nW;
    facing = dot(normalize(-vp.xyz), nV);
    if (screen) vis = smoothstep(-0.02, 0.32, facing);
  }
  vec4 clip = u_proj*vp;
  vec2 ndc = clip.xy/clip.w;
  vec2 d = (ndc - u_mouse)*vec2(u_aspect, 1.0);
  float dist = length(d);
  if (u_motion == 5) {
    float prox = u_ptr*exp(-dist*dist*2.4);
    float breathe = 0.5 + 0.5*sin(u_time*0.4 + seed*6.283 + world.y*0.25);
    float amt = (1.0 - prox)*(0.08 + 0.92*breathe*breathe);
    vec3 rd = vec3(h21(vec2(a_rand*313.7, 1.0)), h21(vec2(a_rand*177.3, 2.0)), h21(vec2(a_rand*91.1, 3.0)))*2.0 - 1.0;
    float sw = u_time*(a_rand - 0.5)*0.9;
    rd.xy = mat2(cos(sw), -sin(sw), sin(sw), cos(sw))*rd.xy;
    world += rd*amt*1.15;
    bright *= mix(1.0, 0.55, amt);
    vp = u_view*vec4(world, 1.0);
    clip = u_proj*vp;
    ndc = clip.xy/clip.w;
  }
  float vz = max(-vp.z, 0.05);
  float df = clamp(1.0 - (vz - u_near)/u_depth, 0.0, 1.0);
  bright *= mix(u_fadeMin, 1.0, df) * smoothstep(0.5, 2.2, vz);
  // Fade a screen out before it reaches the camera. Without this, a TV that
  // drifts past the near plane keeps drawing at full size and fills the frame.
  bright *= mix(1.0, smoothstep(u_near, u_near*1.7, vz), u_nearFade);
  if (u_motion != 5) {
    float f = u_field*exp(-dist*dist*12.0);
    vec2 dir = d/max(dist, 1e-4);
    vec2 push = (dir*(0.5 + 0.7*a_rand) + vec2(-dir.y, dir.x)*(a_rand - 0.5)*0.6)*f*0.026;
    ndc += push/vec2(u_aspect, 1.0);
    bright *= 1.0 + f*0.7;
    clip.xy = ndc*clip.w;
  }
  float edge = smoothstep(-0.4, 1.15, ndc.x)*0.42 + (1.0 - df)*0.35;
  col = mix(col, u_tint*max(luma(col), 0.05)*1.7, clamp(edge,0.0,1.0)*(1.0 - u_broadcast));
  float px = worldSize*u_focalPx/vz;
  if (grid) px *= mix(0.62, 1.0, clamp(facing, 0.0, 1.0));
  float k = clamp(px/1.4, 0.0, 1.0);
  px = clamp(px, 1.4, 32.0);
  gl_PointSize = px*pad;
  v_sh = vec4(shape, pad, glyph, 0.0);
  vec3 axV = mat3(u_view)*qrot(q, vec3(1.0, 0.0, 0.0));
  v_rot = normalize(axV.xy + vec2(1e-5, 0.0));
  v_col = col*bright*u_exposure*vis*k;
  gl_Position = (worldSize <= 0.0 || k <= 0.0) ? vec4(2.0, 2.0, 2.0, 1.0) : clip;
})GLSL";

const char* const kPTS_FS = R"GLSL(#version 330 core
precision highp float;
in vec3 v_col;
in vec4 v_sh;
in vec2 v_rot;
uniform float u_glow;
uniform sampler2D u_atlas;
out vec4 o;
void main(){
  vec2 c = gl_PointCoord*2.0 - 1.0;
  int s = int(v_sh.x + 0.5);
  float a = 0.0;
  if (s == 0) {
    float d2 = dot(c,c);
    if (d2 > 1.0) discard;
    float inner = 1.0/v_sh.y;
    float d = sqrt(d2);
    a = (1.0 - smoothstep(inner*0.4, inner, d)) + exp(-d2*4.5)*(1.0 - d2)*u_glow*0.3;
  } else {
    vec2 q = c*v_sh.y;
    if (s == 1) {
      a = 1.0 - smoothstep(0.78, 1.0, length(q));
    } else if (s == 3) {
      if (max(abs(q.x), abs(q.y)) > 1.0) discard;
      vec2 g = q*0.5 + 0.5;
      a = texture(u_atlas, vec2((v_sh.z + g.x)/16.0, g.y)).r;
    } else if (s == 6) {
      float d = length(q);
      a = smoothstep(0.46, 0.6, d)*(1.0 - smoothstep(0.84, 1.0, d));
    } else if (s == 7) {
      vec2 e = abs(q);
      a = max(step(e.x, 0.15)*step(e.y, 0.96), step(e.y, 0.15)*step(e.x, 0.96));
    } else {
      vec2 qq = vec2(q.x, -q.y);
      vec2 r = vec2(dot(qq, v_rot), dot(qq, vec2(-v_rot.y, v_rot.x)));
      vec2 e = abs(r);
      if (max(e.x, e.y) > 1.0) discard;
      if (s == 2) {
        a = step(max(e.x, e.y), 0.84);
      } else if (s == 4) {
        a = 1.0 - smoothstep(0.2, 0.36, e.y);
      } else if (s == 5) {
        float x3 = (r.x*0.5 + 0.5)*3.0;
        float t3 = floor(x3);
        float fx = abs(fract(x3) - 0.5);
        float stripe = (1.0 - smoothstep(0.26, 0.42, fx))*(1.0 - smoothstep(0.6, 0.92, e.y));
        vec3 m = vec3(float(t3 < 0.5), float(t3 > 0.5 && t3 < 1.5), float(t3 > 1.5));
        o = vec4(v_col*m*stripe, 1.0);
        return;
      } else {
        a = 1.0;
      }
    }
  }
  if (a <= 0.003) discard;
  o = vec4(v_col*a, 1.0);
})GLSL";

const char* const kQUAD_VS = R"GLSL(#version 330 core
const vec2 P[3] = vec2[3](vec2(-1.0,-1.0), vec2(3.0,-1.0), vec2(-1.0,3.0));
void main(){ gl_Position = vec4(P[gl_VertexID], 0.0, 1.0); })GLSL";

const char* const kCOMP_FS = R"GLSL(#version 330 core
precision highp float;
uniform sampler2D u_scene;
uniform vec2 u_res;
uniform float u_gt, u_grain, u_scan, u_dpr, u_bloom, u_chroma;
uniform vec3 u_bg, u_spill;
out vec4 o;
float h21(vec2 p){ vec3 p3 = fract(vec3(p.xyx)*0.1031); p3 += dot(p3, p3.yzx+33.33); return fract((p3.x+p3.y)*p3.z); }
void main(){
  vec2 uv = gl_FragCoord.xy/u_res;
  vec2 q = uv - 0.5;
  vec2 p = q*vec2(u_res.x/u_res.y, 1.0);
  float r2 = dot(p,p);
  vec3 col = u_bg*(1.3 - r2*0.9) + u_spill*0.03*exp(-r2*2.4);
  col += (h21(gl_FragCoord.xy + fract(u_gt*13.7)*vec2(417.0, 239.0)) - 0.5)*0.028*u_grain;
  vec3 sc;
  if (u_chroma > 0.001) {
    vec2 off = q*u_chroma*0.014;
    sc = vec3(textureLod(u_scene, uv + off, 0.0).r, textureLod(u_scene, uv, 0.0).g, textureLod(u_scene, uv - off, 0.0).b);
  } else {
    sc = textureLod(u_scene, uv, 0.0).rgb;
  }
  if (u_bloom > 0.001) {
    float lb = log2(u_dpr);
    vec3 b = textureLod(u_scene, uv, lb + 1.5).rgb*0.3 + textureLod(u_scene, uv, lb + 3.0).rgb*0.5
           + textureLod(u_scene, uv, lb + 4.5).rgb*0.75 + textureLod(u_scene, uv, lb + 6.0).rgb*1.0;
    sc += b*u_bloom*1.5;
  }
  col += sc;
  float s = step(0.5, fract(gl_FragCoord.y/(3.0*u_dpr)));
  float g = h21(gl_FragCoord.xy + fract(u_gt*9.1)*vec2(127.0, 311.0)) - 0.5;
  col *= (1.0 - u_scan*0.15*s)*(1.0 + g*0.3*u_grain)*(1.0 - dot(q,q)*0.6);
  float fade = clamp((1.0 - length((uv - 0.5) / 0.75)) / 0.3, 0.0, 1.0);
  o = vec4(clamp(col, 0.0, 1.0), 1.0) * fade;
})GLSL";

} // namespace


namespace seathub {

namespace {
const double kTanHalf = 0.34432761328966521;
const double kExposure = 1.15 * 1.08;
const double kBloom = 0.12;
const double kStaticRate = 6.0;
const double kTempo = 0.3;
const double kGlow = 0.55;
const double kField = 0.12;
const GLfloat kPalLo[3] = {0.30f, 0.30f, 0.34f};
const GLfloat kPalMid[3] = {0.62f, 0.60f, 0.62f};
const GLfloat kPalHi[3] = {1.00f, 1.00f, 1.00f};
const GLfloat kPalTint[3] = {0.45f, 0.35f, 0.60f};
const GLfloat kPalBg[3] = {0.009f, 0.009f, 0.011f};
const GLfloat kPalSpill[3] = {0.7f, 0.75f, 1.0f};
const unsigned int kProgramPointSize = 0x8642; // GL_PROGRAM_POINT_SIZE
const unsigned int kFramebufferComplete = 0x8CD5; // GL_FRAMEBUFFER_COMPLETE

struct PUniforms {
    GLint proj = -1, view = -1, time = -1, staticRate = -1, tempo = -1, focalPx = -1, glow = -1;
    GLint field = -1, ptr = -1, exposure = -1, broadcast = -1, lift = -1, nearFade = -1, aspect = -1;
    GLint nearP = -1, depth = -1, fadeMin = -1, dotScreen = -1, snap = -1, style = -1, motion = -1;
    GLint mouse = -1, cell = -1, lo = -1, mid = -1, hi = -1, tint = -1, tv = -1, atlas = -1;
};

struct CUniforms {
    GLint scene = -1, res = -1, gt = -1, grain = -1, scan = -1, dpr = -1, bloom = -1, chroma = -1;
    GLint bg = -1, spill = -1;
};
} // namespace

class TvWallItem::Worker : public QObject, protected QOpenGLExtraFunctions
{
public:
    Worker(TvWallItem* item, QOpenGLContext* ctx, QOffscreenSurface* surface, bool animate,
           double logicalW, double logicalH)
        : m_item(item), m_ctx(ctx), m_surface(surface), m_animate(animate),
          m_logicalW(logicalW > 0.0 ? logicalW : 1.0), m_logicalH(logicalH > 0.0 ? logicalH : 1.0)
    {
    }

    void start()
    {
        if (m_failed || m_ready)
            return;
        if (!m_ctx || !m_surface) {
            fail(QStringLiteral("no OpenGL context"));
            return;
        }
        if (!m_ctx->makeCurrent(m_surface)) {
            fail(QStringLiteral("OpenGL context could not be made current"));
            return;
        }
        initializeOpenGLFunctions();
        m_glInit = true;
        if (m_ctx->isOpenGLES()) {
            fail(QStringLiteral("OpenGL ES is not supported"));
            return;
        }
        GLint major = 0, minor = 0;
        glGetIntegerv(GL_MAJOR_VERSION, &major);
        glGetIntegerv(GL_MINOR_VERSION, &minor);
        if (major < 3 || (major == 3 && minor < 3)) {
            fail(QStringLiteral("OpenGL 3.3 needed (found %1.%2)").arg(major).arg(minor));
            return;
        }
        const GLubyte* r = glGetString(GL_RENDERER);
        const QString renderer = r ? QString::fromLatin1(reinterpret_cast<const char*>(r)) : QString();
        if (renderer.contains(QStringLiteral("GDI Generic"), Qt::CaseInsensitive)
            || renderer.contains(QStringLiteral("llvmpipe"), Qt::CaseInsensitive)
            || renderer.contains(QStringLiteral("SwiftShader"), Qt::CaseInsensitive)) {
            fail(QStringLiteral("no real graphics device (%1)").arg(renderer));
            return;
        }
        QString err;
        if (!buildPrograms(&err)) {
            fail(QStringLiteral("shader failed: %1").arg(err));
            return;
        }
        m_scene.initialize(m_animate, m_logicalW, m_logicalH);
        if (!buildGeometry(&err)) {
            fail(QStringLiteral("geometry failed: %1").arg(err));
            return;
        }
        m_clock.start();
        m_haveLast = false;
        m_ready = true;
        TvWallItem* item = m_item;
        QMetaObject::invokeMethod(item, [item]() { item->handleReady(); }, Qt::QueuedConnection);
    }

    void shutdown()
    {
        if (m_ctx) {
            if (m_glInit && QOpenGLContext::currentContext() == m_ctx) {
                releaseGl();
                m_ctx->doneCurrent();
            }
            delete m_ctx;
            m_ctx = nullptr;
        }
        m_ready = false;
    }

    void setAnimate(bool animate)
    {
        if (m_animate == animate)
            return;
        m_animate = animate;
        m_scene.setAnimate(animate);
        m_haveLast = false;
    }

    void pointerMove(double x, double y) { m_scene.pointerMove(x, y); }
    void pointerDown() { m_scene.pointerDown(); }
    void pointerUp() { m_scene.pointerUp(); }
    void click() { m_scene.click(); }
    void pointerLeave() { m_scene.pointerLeave(); }

    void render(int epoch, double logicalW, double logicalH, double dpr, int pixelW, int pixelH)
    {
        if (!m_ready || m_failed)
            return;
        if (logicalW <= 0.0 || logicalH <= 0.0 || pixelW <= 0 || pixelH <= 0)
            return;
        QElapsedTimer t;
        t.start();
        m_scene.setLogicalSize(logicalW, logicalH);
        double dt = 0.0;
        if (m_animate) {
            qint64 now = m_clock.nsecsElapsed();
            if (m_haveLast)
                dt = qMin(0.05, double(now - m_lastNs) / 1e9);
            else
                dt = 0.016;
            m_lastNs = now;
            m_haveLast = true;
        }
        m_scene.update(dt);
        m_scene.upload();
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, m_tvTex);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, m_scene.tvCount(), 4, GL_RGBA, GL_FLOAT,
                        m_scene.textureData().data());
        if (!ensureTargets(pixelW, pixelH)) {
            fail(QStringLiteral("framebuffer incomplete"));
            return;
        }
        drawFrame(pixelW, pixelH, dpr);
        glBindFramebuffer(GL_FRAMEBUFFER, m_outFbo);
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        m_pixels.resize(size_t(pixelW) * size_t(pixelH) * 4);
        glReadPixels(0, 0, pixelW, pixelH, GL_RGBA, GL_UNSIGNED_BYTE, m_pixels.data());
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        QImage img(pixelW, pixelH, QImage::Format_RGBA8888_Premultiplied);
        const int rowBytes = pixelW * 4;
        for (int y = 0; y < pixelH; ++y) {
            std::memcpy(img.scanLine(y),
                        m_pixels.data() + size_t(pixelH - 1 - y) * size_t(rowBytes),
                        size_t(rowBytes));
        }
        const qint64 wallNs = t.nsecsElapsed();
        const std::vector<int> chs = m_scene.channels();
        QVector<int> qch;
        qch.reserve(int(chs.size()));
        for (size_t i = 0; i < chs.size(); ++i)
            qch.append(chs[i]);
        const std::vector<std::array<double, 2>> cs = m_scene.setCenters(logicalW, logicalH);
        QVector<QPointF> centers;
        centers.reserve(int(cs.size()));
        for (size_t i = 0; i < cs.size(); ++i)
            centers.append(QPointF(cs[i][0], cs[i][1]));
        TvWallItem* item = m_item;
        QMetaObject::invokeMethod(item, [item, epoch, img, qch, centers, wallNs]() {
            item->handlePicture(epoch, img, qch, centers, wallNs);
        }, Qt::QueuedConnection);
    }

private:
    void fail(const QString& reason)
    {
        if (m_failed)
            return;
        m_failed = true;
        if (m_glInit && m_ctx && QOpenGLContext::currentContext() == m_ctx) {
            releaseGl();
            m_ctx->doneCurrent();
        }
        m_ready = false;
        TvWallItem* item = m_item;
        QMetaObject::invokeMethod(item, [item, reason]() { item->handleFailed(reason); },
                                  Qt::QueuedConnection);
    }

    GLuint compileShader(GLenum type, const char* src, QString* err)
    {
        GLuint s = glCreateShader(type);
        glShaderSource(s, 1, &src, nullptr);
        glCompileShader(s);
        GLint ok = 0;
        glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
        if (!ok) {
            char log[2048];
            GLsizei n = 0;
            glGetShaderInfoLog(s, sizeof(log) - 1, &n, log);
            log[n < 0 ? 0 : (n > int(sizeof(log) - 1) ? int(sizeof(log) - 1) : n)] = 0;
            *err = QString::fromLatin1(log);
            glDeleteShader(s);
            return 0;
        }
        return s;
    }

    GLuint linkProgram(const char* vs, const char* fs, QString* err)
    {
        QString e;
        GLuint v = compileShader(GL_VERTEX_SHADER, vs, &e);
        if (!v) {
            *err = QStringLiteral("vertex: ") + e;
            return 0;
        }
        GLuint f = compileShader(GL_FRAGMENT_SHADER, fs, &e);
        if (!f) {
            glDeleteShader(v);
            *err = QStringLiteral("fragment: ") + e;
            return 0;
        }
        GLuint p = glCreateProgram();
        glAttachShader(p, v);
        glAttachShader(p, f);
        glLinkProgram(p);
        glDeleteShader(v);
        glDeleteShader(f);
        GLint ok = 0;
        glGetProgramiv(p, GL_LINK_STATUS, &ok);
        if (!ok) {
            char log[2048];
            GLsizei n = 0;
            glGetProgramInfoLog(p, sizeof(log) - 1, &n, log);
            log[n < 0 ? 0 : (n > int(sizeof(log) - 1) ? int(sizeof(log) - 1) : n)] = 0;
            *err = QStringLiteral("link: ") + QString::fromLatin1(log);
            glDeleteProgram(p);
            return 0;
        }
        return p;
    }

    bool buildPrograms(QString* err)
    {
        m_pProg = linkProgram(kPTS_VS, kPTS_FS, err);
        if (!m_pProg)
            return false;
        m_cpProg = linkProgram(kQUAD_VS, kCOMP_FS, err);
        if (!m_cpProg)
            return false;
        m_pu.proj = glGetUniformLocation(m_pProg, "u_proj");
        m_pu.view = glGetUniformLocation(m_pProg, "u_view");
        m_pu.time = glGetUniformLocation(m_pProg, "u_time");
        m_pu.staticRate = glGetUniformLocation(m_pProg, "u_staticRate");
        m_pu.tempo = glGetUniformLocation(m_pProg, "u_tempo");
        m_pu.focalPx = glGetUniformLocation(m_pProg, "u_focalPx");
        m_pu.glow = glGetUniformLocation(m_pProg, "u_glow");
        m_pu.field = glGetUniformLocation(m_pProg, "u_field");
        m_pu.ptr = glGetUniformLocation(m_pProg, "u_ptr");
        m_pu.exposure = glGetUniformLocation(m_pProg, "u_exposure");
        m_pu.broadcast = glGetUniformLocation(m_pProg, "u_broadcast");
        m_pu.lift = glGetUniformLocation(m_pProg, "u_lift");
        m_pu.nearFade = glGetUniformLocation(m_pProg, "u_nearFade");
        m_pu.aspect = glGetUniformLocation(m_pProg, "u_aspect");
        m_pu.nearP = glGetUniformLocation(m_pProg, "u_near");
        m_pu.depth = glGetUniformLocation(m_pProg, "u_depth");
        m_pu.fadeMin = glGetUniformLocation(m_pProg, "u_fadeMin");
        m_pu.dotScreen = glGetUniformLocation(m_pProg, "u_dotScreen");
        m_pu.snap = glGetUniformLocation(m_pProg, "u_snap");
        m_pu.style = glGetUniformLocation(m_pProg, "u_style");
        m_pu.motion = glGetUniformLocation(m_pProg, "u_motion");
        m_pu.mouse = glGetUniformLocation(m_pProg, "u_mouse");
        m_pu.cell = glGetUniformLocation(m_pProg, "u_cell");
        m_pu.lo = glGetUniformLocation(m_pProg, "u_lo");
        m_pu.mid = glGetUniformLocation(m_pProg, "u_mid");
        m_pu.hi = glGetUniformLocation(m_pProg, "u_hi");
        m_pu.tint = glGetUniformLocation(m_pProg, "u_tint");
        m_pu.tv = glGetUniformLocation(m_pProg, "u_tv");
        m_pu.atlas = glGetUniformLocation(m_pProg, "u_atlas");
        m_cu.scene = glGetUniformLocation(m_cpProg, "u_scene");
        m_cu.res = glGetUniformLocation(m_cpProg, "u_res");
        m_cu.gt = glGetUniformLocation(m_cpProg, "u_gt");
        m_cu.grain = glGetUniformLocation(m_cpProg, "u_grain");
        m_cu.scan = glGetUniformLocation(m_cpProg, "u_scan");
        m_cu.dpr = glGetUniformLocation(m_cpProg, "u_dpr");
        m_cu.bloom = glGetUniformLocation(m_cpProg, "u_bloom");
        m_cu.chroma = glGetUniformLocation(m_cpProg, "u_chroma");
        m_cu.bg = glGetUniformLocation(m_cpProg, "u_bg");
        m_cu.spill = glGetUniformLocation(m_cpProg, "u_spill");
        return true;
    }

    bool buildGeometry(QString*)
    {
        const int n = m_scene.tvCount();
        const std::vector<float>& pts = m_scene.points();
        glGenVertexArrays(1, &m_vao);
        glBindVertexArray(m_vao);
        glGenBuffers(1, &m_vbo);
        glBindBuffer(GL_ARRAY_BUFFER, m_vbo);
        glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(pts.size() * sizeof(float)), pts.data(), GL_STATIC_DRAW);
        const int stride = TvWallScene::kStride * int(sizeof(float));
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void*>(0));
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void*>(12));
        glEnableVertexAttribArray(2);
        glVertexAttribPointer(2, 1, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void*>(28));
        glBindVertexArray(0);
        glBindBuffer(GL_ARRAY_BUFFER, 0);

        glGenVertexArrays(1, &m_quadVao);

        glGenTextures(1, &m_tvTex);
        glBindTexture(GL_TEXTURE_2D, m_tvTex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, n, 4, 0, GL_RGBA, GL_FLOAT,
                     m_scene.textureData().data());
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

        const unsigned char white[4] = {255, 255, 255, 255};
        glGenTextures(1, &m_atlasTex);
        glBindTexture(GL_TEXTURE_2D, m_atlasTex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, white);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glBindTexture(GL_TEXTURE_2D, 0);
        return true;
    }

    void releaseTargets()
    {
        if (m_sceneTex) {
            glDeleteTextures(1, &m_sceneTex);
            m_sceneTex = 0;
        }
        if (m_outTex) {
            glDeleteTextures(1, &m_outTex);
            m_outTex = 0;
        }
        if (m_sceneFbo) {
            glDeleteFramebuffers(1, &m_sceneFbo);
            m_sceneFbo = 0;
        }
        if (m_outFbo) {
            glDeleteFramebuffers(1, &m_outFbo);
            m_outFbo = 0;
        }
        m_w = 0;
        m_h = 0;
    }

    void releaseGl()
    {
        releaseTargets();
        if (m_tvTex) {
            glDeleteTextures(1, &m_tvTex);
            m_tvTex = 0;
        }
        if (m_atlasTex) {
            glDeleteTextures(1, &m_atlasTex);
            m_atlasTex = 0;
        }
        if (m_vbo) {
            glDeleteBuffers(1, &m_vbo);
            m_vbo = 0;
        }
        if (m_vao) {
            glDeleteVertexArrays(1, &m_vao);
            m_vao = 0;
        }
        if (m_quadVao) {
            glDeleteVertexArrays(1, &m_quadVao);
            m_quadVao = 0;
        }
        if (m_pProg) {
            glDeleteProgram(m_pProg);
            m_pProg = 0;
        }
        if (m_cpProg) {
            glDeleteProgram(m_cpProg);
            m_cpProg = 0;
        }
    }

    bool ensureTargets(int w, int h)
    {
        if (m_sceneTex && m_outTex && m_w == w && m_h == h)
            return true;
        releaseTargets();
        glGenTextures(1, &m_sceneTex);
        glBindTexture(GL_TEXTURE_2D, m_sceneTex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glGenFramebuffers(1, &m_sceneFbo);
        glBindFramebuffer(GL_FRAMEBUFFER, m_sceneFbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_sceneTex, 0);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != kFramebufferComplete) {
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
            releaseTargets();
            return false;
        }

        glGenTextures(1, &m_outTex);
        glBindTexture(GL_TEXTURE_2D, m_outTex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glGenFramebuffers(1, &m_outFbo);
        glBindFramebuffer(GL_FRAMEBUFFER, m_outFbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_outTex, 0);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != kFramebufferComplete) {
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
            releaseTargets();
            return false;
        }
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glBindTexture(GL_TEXTURE_2D, 0);
        m_w = w;
        m_h = h;
        return true;
    }

    void drawFrame(int pixelW, int pixelH, double dpr)
    {
        const TvWallScene& s = m_scene;
        glViewport(0, 0, pixelW, pixelH);

        glBindFramebuffer(GL_FRAMEBUFFER, m_sceneFbo);
        glDisable(GL_BLEND);
        glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE);
        glEnable(kProgramPointSize);
        glUseProgram(m_pProg);
        GLfloat proj[16], view[16];
        for (int i = 0; i < 16; ++i) {
            proj[i] = float(s.projectionMatrix()[i]);
            view[i] = float(s.viewMatrix()[i]);
        }
        glUniformMatrix4fv(m_pu.proj, 1, GL_FALSE, proj);
        glUniformMatrix4fv(m_pu.view, 1, GL_FALSE, view);
        glUniform1f(m_pu.time, float(s.time()));
        glUniform1f(m_pu.staticRate, float(kStaticRate));
        glUniform1f(m_pu.tempo, float(kTempo));
        glUniform1f(m_pu.focalPx, float((pixelH / 2.0) / kTanHalf));
        glUniform1f(m_pu.glow, float(kGlow));
        glUniform1f(m_pu.field, float(kField * s.pointerAmount()));
        glUniform1f(m_pu.ptr, float(s.pointerAmount()));
        glUniform1f(m_pu.exposure, float(kExposure));
        glUniform1f(m_pu.broadcast, 1.0f);
        glUniform1f(m_pu.lift, 1.0f);
        glUniform1f(m_pu.nearFade, 0.0f);
        glUniform1f(m_pu.aspect, float(s.aspect()));
        glUniform1f(m_pu.nearP, float(s.nearPlane()));
        glUniform1f(m_pu.depth, float(s.depth()));
        glUniform1f(m_pu.fadeMin, float(s.fadeMin()));
        glUniform1f(m_pu.dotScreen, float(s.dotScreen()));
        glUniform1f(m_pu.snap, float(s.snap()));
        glUniform1i(m_pu.style, 2);
        glUniform1i(m_pu.motion, 0);
        glUniform2f(m_pu.mouse, float(s.mouseX()), float(s.mouseY()));
        glUniform2f(m_pu.cell, float(s.cellX()), float(s.cellY()));
        glUniform3fv(m_pu.lo, 1, kPalLo);
        glUniform3fv(m_pu.mid, 1, kPalMid);
        glUniform3fv(m_pu.hi, 1, kPalHi);
        glUniform3fv(m_pu.tint, 1, kPalTint);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, m_tvTex);
        glUniform1i(m_pu.tv, 0);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, m_atlasTex);
        glUniform1i(m_pu.atlas, 1);
        glBindVertexArray(m_vao);
        glDrawArrays(GL_POINTS, 0, s.pointCount());
        glBindVertexArray(0);

        glBindFramebuffer(GL_FRAMEBUFFER, m_outFbo);
        glDisable(GL_BLEND);
        glActiveTexture(GL_TEXTURE2);
        glBindTexture(GL_TEXTURE_2D, m_sceneTex);
        glGenerateMipmap(GL_TEXTURE_2D);
        glUseProgram(m_cpProg);
        glUniform1i(m_cu.scene, 2);
        glUniform2f(m_cu.res, float(pixelW), float(pixelH));
        glUniform1f(m_cu.gt, 0.0f);
        glUniform1f(m_cu.grain, 0.0f);
        glUniform1f(m_cu.scan, 0.0f);
        glUniform1f(m_cu.dpr, float(dpr));
        glUniform1f(m_cu.bloom, float(kBloom));
        glUniform1f(m_cu.chroma, 0.0f);
        glUniform3fv(m_cu.bg, 1, kPalBg);
        glUniform3fv(m_cu.spill, 1, kPalSpill);
        glBindVertexArray(m_quadVao);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glBindVertexArray(0);
        glActiveTexture(GL_TEXTURE0);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
    }

    TvWallItem* m_item = nullptr;
    QOpenGLContext* m_ctx = nullptr;
    QOffscreenSurface* m_surface = nullptr;
    bool m_animate = true;
    bool m_glInit = false;
    bool m_ready = false;
    bool m_failed = false;
    double m_logicalW = 1.0;
    double m_logicalH = 1.0;
    QElapsedTimer m_clock;
    qint64 m_lastNs = 0;
    bool m_haveLast = false;
    TvWallScene m_scene;
    GLuint m_pProg = 0;
    GLuint m_cpProg = 0;
    GLuint m_vao = 0;
    GLuint m_vbo = 0;
    GLuint m_quadVao = 0;
    GLuint m_tvTex = 0;
    GLuint m_atlasTex = 0;
    GLuint m_sceneTex = 0;
    GLuint m_sceneFbo = 0;
    GLuint m_outTex = 0;
    GLuint m_outFbo = 0;
    int m_w = 0;
    int m_h = 0;
    std::vector<unsigned char> m_pixels;
    PUniforms m_pu;
    CUniforms m_cu;
};

bool TvWallItem::s_unavailableForTests = false;

TvWallItem::TvWallItem(QQuickItem* parent)
    : QQuickItem(parent)
{
    setFlag(ItemHasContents, true);
    setAcceptedMouseButtons(Qt::LeftButton);
    setAcceptHoverEvents(true);
    setCursor(QCursor(Qt::ArrowCursor));
    m_clock.start();
    m_statsClock.start();
    m_stateTimer = new QTimer(this);
    m_stateTimer->setInterval(50);
    connect(m_stateTimer, &QTimer::timeout, this, &TvWallItem::updateRunning);
    m_stateTimer->start();
    m_requestTimer = new QTimer(this);
    m_requestTimer->setSingleShot(true);
    connect(m_requestTimer, &QTimer::timeout, this, &TvWallItem::maybeRequest);
    connect(this, &QQuickItem::windowChanged, this, &TvWallItem::onWindowChanged);
    connect(this, &QQuickItem::visibleChanged, this, &TvWallItem::updateRunning);
}

TvWallItem::~TvWallItem()
{
    if (m_stateTimer)
        m_stateTimer->stop();
    if (m_requestTimer)
        m_requestTimer->stop();
    stopWorker();
    if (m_surface) {
        delete m_surface;
        m_surface = nullptr;
    }
    removeMarkIfOwned();
}

void TvWallItem::setUnavailableForTests(bool unavailable)
{
    s_unavailableForTests = unavailable;
}

void TvWallItem::setAnimate(bool animate)
{
    if (m_animate == animate)
        return;
    m_animate = animate;
    m_dirty = true;
    emit animateChanged();
    if (m_worker && m_thread && m_thread->isRunning()) {
        Worker* w = m_worker;
        QMetaObject::invokeMethod(w, [w, animate]() { w->setAnimate(animate); }, Qt::QueuedConnection);
    }
    if (m_running)
        maybeRequest();
}

void TvWallItem::setPaused(bool paused)
{
    if (m_paused == paused)
        return;
    m_paused = paused;
    emit pausedChanged();
    updateRunning();
}

QImage TvWallItem::lastPicture() const
{
    QMutexLocker lock(&m_pictureMutex);
    return m_picture;
}

QVector<int> TvWallItem::channels() const
{
    QMutexLocker lock(&m_pictureMutex);
    return m_channels;
}

QVector<QPointF> TvWallItem::setCenters() const
{
    QMutexLocker lock(&m_pictureMutex);
    return m_centers;
}

QVector<qint64> TvWallItem::pictureTimesMs() const
{
    return m_pictureTimesMs;
}

void TvWallItem::resetStats()
{
    m_picturesDrawn = 0;
    m_mainNanos = 0;
    m_wallNanos = 0;
    m_pictureTimesMs.clear();
    m_statsClock.restart();
    emit picturesDrawnChanged();
}

void TvWallItem::componentComplete()
{
    QQuickItem::componentComplete();
    m_complete = true;
    ensureStarted();
    updateRunning();
}

void TvWallItem::onWindowChanged(QQuickWindow* window)
{
    if (m_window)
        disconnect(m_window, nullptr, this, nullptr);
    m_window = window;
    if (window) {
        connect(window, &QWindow::visibleChanged, this, &TvWallItem::updateRunning);
        connect(window, &QWindow::visibilityChanged, this, &TvWallItem::updateRunning);
        connect(window, &QWindow::windowStateChanged, this, &TvWallItem::updateRunning);
    }
    if (m_complete && window)
        ensureStarted();
    updateRunning();
}

void TvWallItem::ensureStarted()
{
    if (m_decided)
        return;
    m_decided = true;
    if (s_unavailableForTests) {
        qWarning().noquote() << "RentaPC TV wall: unavailable (disabled for tests)";
        return;
    }
    QSettings settings;
    const QString mark = settings.value(QStringLiteral("seathub/wallopening")).toString();
    if (mark == QStringLiteral(SEATHUB_VERSION)) {
        qWarning().noquote() << "RentaPC TV wall: unavailable (previous opening of this version did not close cleanly)";
        return;
    }
    settings.setValue(QStringLiteral("seathub/wallopening"), QStringLiteral(SEATHUB_VERSION));
    settings.sync();
    m_wroteMark = true;

    QSurfaceFormat fmt;
    fmt.setVersion(3, 3);
    fmt.setProfile(QSurfaceFormat::CoreProfile);
    fmt.setRenderableType(QSurfaceFormat::OpenGL);
    fmt.setDepthBufferSize(0);
    fmt.setStencilBufferSize(0);
    m_surface = new QOffscreenSurface();
    m_surface->setFormat(fmt);
    m_surface->create();
    if (!m_surface->isValid()) {
        handleFailed(QStringLiteral("offscreen surface unavailable"));
        return;
    }
    QOpenGLContext* ctx = new QOpenGLContext();
    ctx->setFormat(fmt);
    if (!ctx->create()) {
        delete ctx;
        handleFailed(QStringLiteral("OpenGL 3.3 context unavailable"));
        return;
    }
    m_thread = new QThread();
    m_worker = new Worker(this, ctx, m_surface, m_animate, width(), height());
    ctx->moveToThread(m_thread);
    m_worker->moveToThread(m_thread);
    Worker* w = m_worker;
    connect(m_thread, &QThread::started, m_worker, [w]() { w->start(); });
    connect(m_thread, &QThread::finished, m_worker, &QObject::deleteLater);
    m_workerStarted = true;
    m_thread->start();
}

void TvWallItem::stopWorker()
{
    if (m_thread) {
        if (m_thread->isRunning()) {
            if (m_worker) {
                Worker* w = m_worker;
                QMetaObject::invokeMethod(w, [w]() { w->shutdown(); }, Qt::BlockingQueuedConnection);
            }
            m_thread->quit();
            m_thread->wait();
        }
        delete m_thread;
        m_thread = nullptr;
        m_worker = nullptr;
    }
    m_workerStarted = false;
    m_inFlight = false;
    m_epoch++;
}

void TvWallItem::removeMarkIfOwned()
{
    if (!m_wroteMark)
        return;
    QSettings settings;
    settings.remove(QStringLiteral("seathub/wallopening"));
    settings.sync();
    m_wroteMark = false;
}

void TvWallItem::updateRunning()
{
    bool should = m_available && !m_paused && m_window && m_complete && isVisible()
                  && width() > 0.0 && height() > 0.0
                  && m_window->isVisible() && m_window->isExposed()
                  && !(m_window->windowState() & Qt::WindowMinimized)
                  && m_window->visibility() != QWindow::Minimized
                  && m_window->visibility() != QWindow::Hidden;
    if (should == m_running)
        return;
    m_running = should;
    if (!m_running) {
        m_epoch++;
        m_inFlight = false;
        if (m_requestTimer)
            m_requestTimer->stop();
    }
    emit runningChanged();
    if (m_running)
        maybeRequest();
}

void TvWallItem::maybeRequest()
{
    if (!m_running || !m_available || m_inFlight || !m_worker || !m_thread || !m_thread->isRunning())
        return;
    if (!m_animate && !m_dirty)
        return;
    const qint64 now = m_clock.elapsed();
    const qint64 wait = 33 - (now - m_lastRequestMs);
    if (wait > 0) {
        if (!m_requestTimer->isActive())
            m_requestTimer->start(int(wait));
        return;
    }
    requestNow();
}

void TvWallItem::requestNow()
{
    if (!m_running || !m_available || m_inFlight || !m_worker)
        return;
    if (!m_animate && !m_dirty)
        return;
    QElapsedTimer t;
    t.start();
    m_lastRequestMs = m_clock.elapsed();
    m_inFlight = true;
    m_dirty = false;
    double dpr = 1.0;
    if (m_window)
        dpr = m_window->effectiveDevicePixelRatio();
    if (!(dpr > 0.0))
        dpr = 1.0;
    if (dpr > 2.0)
        dpr = 2.0;
    const int pw = qMax(1, qRound(width() * dpr));
    const int ph = qMax(1, qRound(height() * dpr));
    const double lw = width();
    const double lh = height();
    const int epoch = m_epoch;
    Worker* w = m_worker;
    QMetaObject::invokeMethod(w, [w, epoch, lw, lh, dpr, pw, ph]() {
        w->render(epoch, lw, lh, dpr, pw, ph);
    }, Qt::QueuedConnection);
    m_mainNanos += t.nsecsElapsed();
}

void TvWallItem::handleReady()
{
    if (m_available)
        return;
    m_available = true;
    emit availableChanged();
    updateRunning();
}

void TvWallItem::handleFailed(const QString& reason)
{
    qWarning().noquote() << "RentaPC TV wall:" << reason;
    removeMarkIfOwned();
    if (m_available) {
        m_available = false;
        emit availableChanged();
    }
    if (m_running) {
        m_running = false;
        emit runningChanged();
    }
    m_epoch++;
    m_inFlight = false;
    stopWorker();
    if (m_surface) {
        delete m_surface;
        m_surface = nullptr;
    }
}

void TvWallItem::handlePicture(int epoch, const QImage& image, const QVector<int>& channels,
                               const QVector<QPointF>& centers, qint64 wallNanos)
{
    if (epoch != m_epoch)
        return;
    QElapsedTimer t;
    t.start();
    m_inFlight = false;
    {
        QMutexLocker lock(&m_pictureMutex);
        m_picture = image;
        m_channels = channels;
        m_centers = centers;
        m_pictureSerial++;
    }
    m_wallNanos += wallNanos;
    m_pictureTimesMs.append(m_statsClock.elapsed());
    if (m_picturesDrawn == 0)
        removeMarkIfOwned();
    m_picturesDrawn++;
    emit picturesDrawnChanged();
    update();
    m_mainNanos += t.nsecsElapsed();
    maybeRequest();
}

void TvWallItem::sendPointerMove(double x, double y)
{
    if (!m_worker || !m_thread || !m_thread->isRunning())
        return;
    Worker* w = m_worker;
    QMetaObject::invokeMethod(w, [w, x, y]() { w->pointerMove(x, y); }, Qt::QueuedConnection);
}

void TvWallItem::sendPointerDown()
{
    if (!m_worker || !m_thread || !m_thread->isRunning())
        return;
    Worker* w = m_worker;
    QMetaObject::invokeMethod(w, [w]() { w->pointerDown(); }, Qt::QueuedConnection);
}

void TvWallItem::sendClick()
{
    if (!m_worker || !m_thread || !m_thread->isRunning())
        return;
    Worker* w = m_worker;
    QMetaObject::invokeMethod(w, [w]() { w->click(); }, Qt::QueuedConnection);
    // With animations off the wall is one finished picture; a click asks for one more.
    m_dirty = true;
    if (m_running)
        maybeRequest();
}

void TvWallItem::sendPointerCancel()
{
    if (!m_worker || !m_thread || !m_thread->isRunning())
        return;
    Worker* w = m_worker;
    QMetaObject::invokeMethod(w, [w]() { w->pointerUp(); }, Qt::QueuedConnection);
}

void TvWallItem::geometryChange(const QRectF& newGeometry, const QRectF& oldGeometry)
{
    QQuickItem::geometryChange(newGeometry, oldGeometry);
    if (newGeometry.size() != oldGeometry.size()) {
        m_dirty = true;
        if (m_running)
            maybeRequest();
    }
}

void TvWallItem::hoverMoveEvent(QHoverEvent* event)
{
    sendPointerMove(event->position().x(), event->position().y());
    event->accept();
}

void TvWallItem::hoverLeaveEvent(QHoverEvent* event)
{
    if (m_worker && m_thread && m_thread->isRunning()) {
        Worker* w = m_worker;
        QMetaObject::invokeMethod(w, [w]() { w->pointerLeave(); }, Qt::QueuedConnection);
    }
    event->accept();
}

void TvWallItem::mousePressEvent(QMouseEvent* event)
{
    if (event->button() != Qt::LeftButton) {
        event->ignore();
        return;
    }
    m_pressed = true;
    m_dragMoved = false;
    m_pressPos = event->position();
    m_pressClock.restart();
    sendPointerMove(event->position().x(), event->position().y());
    sendPointerDown();
    event->accept();
}

void TvWallItem::mouseMoveEvent(QMouseEvent* event)
{
    if (!m_pressed) {
        event->ignore();
        return;
    }
    const QPointF d = event->position() - m_pressPos;
    if (std::hypot(d.x(), d.y()) > 5.0)
        m_dragMoved = true;
    sendPointerMove(event->position().x(), event->position().y());
    event->accept();
}

void TvWallItem::mouseReleaseEvent(QMouseEvent* event)
{
    if (event->button() != Qt::LeftButton || !m_pressed) {
        event->ignore();
        return;
    }
    m_pressed = false;
    if (!m_dragMoved && m_pressClock.elapsed() < 400)
        sendClick();
    else
        sendPointerCancel();
    event->accept();
}

void TvWallItem::mouseUngrabEvent()
{
    if (m_pressed) {
        m_pressed = false;
        sendPointerCancel();
    }
}

QSGNode* TvWallItem::updatePaintNode(QSGNode* oldNode, UpdatePaintNodeData*)
{
    QSGSimpleTextureNode* node = static_cast<QSGSimpleTextureNode*>(oldNode);
    QImage img;
    int serial = 0;
    {
        QMutexLocker lock(&m_pictureMutex);
        serial = m_pictureSerial;
        if (serial != m_textureSerial)
            img = m_picture;
    }
    if (!m_window)
        return node;
    if (!node) {
        node = new QSGSimpleTextureNode();
        node->setOwnsTexture(true);
        node->setFiltering(QSGTexture::Linear);
    }
    if (serial != m_textureSerial) {
        if (!img.isNull()) {
            QSGTexture* tex = m_window->createTextureFromImage(img);
            if (tex) {
                node->setOwnsTexture(true);
                node->setTexture(tex);
            }
        }
        m_textureSerial = serial;
    }
    node->setRect(boundingRect());
    return node;
}

} // namespace seathub
