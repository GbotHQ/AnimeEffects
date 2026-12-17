#version 330

// uBrushHardness, uBrushAmount and brushFalloff() are prepended by
// ffd::TaskResource. One stamp of the FFD smooth mode: one neighbour-average
// relaxation step over the CURRENT deformation offsets, weighted by the shared
// brush falloff and the stamp amount. The rest mesh is never moved.

in vec3 inPosition;
in vec3 inWorldPosition;
in vec3 inOriginPosition;
in ivec2 inIndexRange;

out vec3 outPosition;

uniform vec2 uBrushCenter;
uniform float uBrushRadius;
uniform float uBrushPressure;
uniform sampler1D uConnections;
uniform int uConnectionCount;

void main(void)
{
    vec3 offset = inPosition - inOriginPosition;
    int indexBegin = inIndexRange.x;
    int indexCount = inIndexRange.y;

    vec3 average = offset;
    if (indexCount > 0)
    {
        average = vec3(0.0);
        for (int i = 0; i < indexCount; ++i)
        {
            vec2 connect = texture(uConnections, (indexBegin + i + 0.5) / uConnectionCount).xy;
            average += vec3(connect, 0.0);
        }
        average /= float(indexCount);
    }

    float distance = length(inWorldPosition.xy - uBrushCenter);
    float weight = brushFalloff(distance, uBrushRadius, uBrushHardness) * uBrushAmount;
    float power = clamp(uBrushPressure * weight, 0.0, 1.0);

    outPosition = inOriginPosition + mix(offset, average, power);
}
