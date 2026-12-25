#version 460 core
#extension GL_EXT_ray_tracing : require

layout(location = 0) rayPayloadInEXT vec4 payload;
hitAttributeEXT vec2 hitAttribute;

void main() {
    payload = vec4(1.0, 0.0, 0.0, 1.0);
}
