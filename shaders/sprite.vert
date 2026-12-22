#version 460
layout(location=0) in vec2 aPos; layout(location=1) in vec2 aUV; layout(location=2) in vec4 aTint; layout(location=3) in vec4 aFlash;
layout(location=0) out vec2 vUV; layout(location=1) out vec4 vTint; layout(location=2) out vec4 vFlash;
layout(std140, binding=0) uniform U { vec4 a, b, c; vec2 hb, uView; };
void main() {
  vUV = aUV; vTint = aTint; vFlash = aFlash;
  gl_Position = vec4(aPos.x / uView.x * 2.0 - 1.0, 1.0 - aPos.y / uView.y * 2.0, 0.0, 1.0);
}
