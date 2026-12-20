#version 460

// The app's own layer over the video. The CPU paints it, with its colours
// already multiplied by their alpha, and the pass blends it as it comes.
layout (location = 0) in vec2 vTextureCoord;
layout (location = 0) out vec4 outColor;

layout (binding = 0) uniform sampler2D hudtex;

void main()
{
    outColor = texture(hudtex, vTextureCoord);
}
