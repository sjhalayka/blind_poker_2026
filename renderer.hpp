// Small OpenGL 4.3 core-profile renderer that offers just enough of the old
// fixed-function API (matrix stack, glBegin(GL_QUADS)-style batches with
// per-vertex colour and texture coordinates, GL_MODULATE texturing) for the
// game's drawing code to stay a line-by-line match of the original.
#pragma once

#include "GL/glew.h"

#include <vector>

#include "mat4.hpp"

class Renderer {
public:
    bool init();
    void shutdown();

    // Matrix state. The original pushes everything onto one stack on top of
    // perspective * lookAt; we do the same.
    void setProjection(const Mat4& p) { projection_ = p; }
    void loadIdentity() { stack_.back() = Mat4::identity(); }
    void pushMatrix() { stack_.push_back(stack_.back()); }
    void popMatrix() { if (stack_.size() > 1) stack_.pop_back(); }
    void translate(float x, float y, float z) { stack_.back() = stack_.back() * Mat4::translation(x, y, z); }
    void rotate(float deg, float x, float y, float z) { stack_.back() = stack_.back() * Mat4::rotation(deg, x, y, z); }
    void scale(float x, float y, float z) { stack_.back() = stack_.back() * Mat4::scaling(x, y, z); }

    // Texturing (GL_TEXTURE_2D enable + bind) and blending toggles.
    void enableTexture(GLuint tex) { texturing_ = true; boundTex_ = tex; }
    void disableTexture() { texturing_ = false; }
    void enableBlend();
    void disableBlend();

    // Quad batch: call begin(), then for each vertex optionally color()/texCoord()
    // followed by vertex(). Every 4 vertices form one quad. end() draws.
    void begin();
    void color(float r, float g, float b, float a = 1.0f) { cr_ = r; cg_ = g; cb_ = b; ca_ = a; }
    void texCoord(float u, float v) { cu_ = u; cv_ = v; }
    void vertex(float x, float y, float z);
    void end();

private:
    struct Vertex {
        float x, y, z;
        float u, v;
        float r, g, b, a;
    };

    GLuint program_ = 0;
    GLuint vao_ = 0;
    GLuint vbo_ = 0;
    GLint locMvp_ = -1;
    GLint locTextured_ = -1;
    GLint locTex_ = -1;
    size_t vboCapacity_ = 0;

    Mat4 projection_ = Mat4::identity();
    std::vector<Mat4> stack_{Mat4::identity()};

    bool texturing_ = false;
    GLuint boundTex_ = 0;

    float cr_ = 1, cg_ = 1, cb_ = 1, ca_ = 1;
    float cu_ = 0, cv_ = 0;
    std::vector<Vertex> quadVerts_;
    std::vector<Vertex> triVerts_;
};

// Uploads an RGBA8 image (row 0 = top) as a GL_LINEAR / GL_REPEAT texture,
// matching the original's glTexParameterf calls.
GLuint createTexture(int width, int height, const unsigned char* rgba);
