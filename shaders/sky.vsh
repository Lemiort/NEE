#version 460 core

// One triangle covering the target on the far plane, so the depth test
// (GL_LEQUAL) keeps it only where no surface was drawn.
void main()
{
    const vec2 positions[3] = vec2[3](
        vec2(-1.0, -1.0), vec2(3.0, -1.0), vec2(-1.0, 3.0));
    gl_Position = vec4(positions[gl_VertexID], 1.0, 1.0);
}
