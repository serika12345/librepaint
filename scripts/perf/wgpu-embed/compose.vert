// SPDX-License-Identifier: GPL-3.0-or-later
// One triangle that covers the render target (the wgpu canvas's vs).
#version 440

void main()
{
    vec2 p = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
