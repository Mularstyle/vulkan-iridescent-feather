#version 450
// One oversized triangle that covers the whole viewport; no vertex buffer.
// Clip-space vertices (-1,-1), (3,-1), (-1,3).
void main() {
    vec2 p = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
