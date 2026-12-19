#include "renderer.hpp"

#include <cstddef>
#include <cstdio>

namespace {

const char* kVertexShader = R"GLSL(
#version 430 core
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec2 aUV;
layout(location = 2) in vec4 aColor;
uniform mat4 uMVP;
out vec2 vUV;
out vec4 vColor;
void main() {
    vUV = aUV;
    vColor = aColor;
    gl_Position = uMVP * vec4(aPos, 1.0);
}
)GLSL";

// GL_MODULATE: fragment = vertex colour * texel when texturing is on.
const char* kFragmentShader = R"GLSL(
#version 430 core
in vec2 vUV;
in vec4 vColor;
uniform sampler2D uTex;
uniform bool uTextured;
out vec4 fragColor;
void main() {
    vec4 c = vColor;
    if (uTextured) c *= texture(uTex, vUV);
    fragColor = c;
}
)GLSL";

GLuint compile(GLenum type, const char* src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[2048];
        glGetShaderInfoLog(s, sizeof(log), nullptr, log);
        std::fprintf(stderr, "Shader compile error: %s\n", log);
        glDeleteShader(s);
        return 0;
    }
    return s;
}

} // namespace

bool Renderer::init() {
    GLuint vs = compile(GL_VERTEX_SHADER, kVertexShader);
    GLuint fs = compile(GL_FRAGMENT_SHADER, kFragmentShader);
    if (!vs || !fs) return false;

    program_ = glCreateProgram();
    glAttachShader(program_, vs);
    glAttachShader(program_, fs);
    glLinkProgram(program_);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = 0;
    glGetProgramiv(program_, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[2048];
        glGetProgramInfoLog(program_, sizeof(log), nullptr, log);
        std::fprintf(stderr, "Program link error: %s\n", log);
        return false;
    }
    locMvp_ = glGetUniformLocation(program_, "uMVP");
    locTextured_ = glGetUniformLocation(program_, "uTextured");
    locTex_ = glGetUniformLocation(program_, "uTex");

    glGenVertexArrays(1, &vao_);
    glGenBuffers(1, &vbo_);
    glBindVertexArray(vao_);
    glBindBuffer(GL_ARRAY_BUFFER, vbo_);
    vboCapacity_ = 4096;
    glBufferData(GL_ARRAY_BUFFER, vboCapacity_ * sizeof(Vertex), nullptr, GL_STREAM_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void*)offsetof(Vertex, x));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void*)offsetof(Vertex, u));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void*)offsetof(Vertex, r));

    glUseProgram(program_);
    glUniform1i(locTex_, 0);
    return true;
}

void Renderer::shutdown() {
    if (vbo_) glDeleteBuffers(1, &vbo_);
    if (vao_) glDeleteVertexArrays(1, &vao_);
    if (program_) glDeleteProgram(program_);
    vbo_ = vao_ = program_ = 0;
}

void Renderer::enableBlend() {
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
}

void Renderer::disableBlend() { glDisable(GL_BLEND); }

void Renderer::begin() { quadVerts_.clear(); }

void Renderer::vertex(float x, float y, float z) {
    quadVerts_.push_back({x, y, z, cu_, cv_, cr_, cg_, cb_, ca_});
}

void Renderer::end() {
    // GL_QUADS -> two triangles per quad, keeping the winding (v0 v1 v2, v0 v2 v3)
    // so back-face culling behaves exactly like the original.
    triVerts_.clear();
    size_t quads = quadVerts_.size() / 4;
    for (size_t q = 0; q < quads; ++q) {
        const Vertex* v = &quadVerts_[q * 4];
        triVerts_.push_back(v[0]);
        triVerts_.push_back(v[1]);
        triVerts_.push_back(v[2]);
        triVerts_.push_back(v[0]);
        triVerts_.push_back(v[2]);
        triVerts_.push_back(v[3]);
    }
    if (triVerts_.empty()) return;

    glUseProgram(program_);
    glBindVertexArray(vao_);
    glBindBuffer(GL_ARRAY_BUFFER, vbo_);
    if (triVerts_.size() > vboCapacity_) {
        vboCapacity_ = triVerts_.size() * 2;
        glBufferData(GL_ARRAY_BUFFER, vboCapacity_ * sizeof(Vertex), nullptr, GL_STREAM_DRAW);
    }
    glBufferSubData(GL_ARRAY_BUFFER, 0, triVerts_.size() * sizeof(Vertex), triVerts_.data());

    Mat4 mvp = projection_ * stack_.back();
    glUniformMatrix4fv(locMvp_, 1, GL_FALSE, mvp.m);
    glUniform1i(locTextured_, texturing_ ? 1 : 0);
    if (texturing_) {
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, boundTex_);
    }
    glDrawArrays(GL_TRIANGLES, 0, (GLsizei)triVerts_.size());
}

GLuint createTexture(int width, int height, const unsigned char* rgba) {
    GLuint tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    glBindTexture(GL_TEXTURE_2D, 0);
    return tex;
}
