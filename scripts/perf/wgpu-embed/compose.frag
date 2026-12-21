// SPDX-License-Identifier: GPL-3.0-or-later
// The overlay over the ink, pixel for pixel (the wgpu canvas's fs).
#version 440

layout(binding = 1) uniform sampler2D ink;
layout(binding = 2) uniform sampler2D over;
layout(location = 0) out vec4 color;

void main()
{
    ivec2 c = ivec2(gl_FragCoord.xy);
    vec4 i = texelFetch(ink, c, 0);
    vec4 o = texelFetch(over, c, 0);
    color = vec4(o.rgb + i.rgb * (1.0 - o.a), 1.0);
}
