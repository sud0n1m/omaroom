#version 440

layout(location = 0) in vec2 textureCoord;
layout(location = 0) out vec4 fragmentColor;

layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;
};

layout(binding = 1) uniform sampler2D yPlane;
layout(binding = 2) uniform sampler2D uPlane;
layout(binding = 3) uniform sampler2D vPlane;

void main()
{
    float y = 1.16438356 * (texture(yPlane, textureCoord).r - 0.06274510);
    float u = texture(uPlane, textureCoord).r - 0.50196078;
    float v = texture(vPlane, textureCoord).r - 0.50196078;
    vec3 rgb = vec3(y + 1.59602678 * v,
                    y - 0.39176229 * u - 0.81296765 * v,
                    y + 2.01723214 * u);
    fragmentColor = vec4(clamp(rgb, 0.0, 1.0), qt_Opacity);
}
