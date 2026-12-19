// The frame is drawn into a 10-bit texture, not straight to the window,
// then copied to it in one pass that dithers: so the faint glows and
// shadows the app draws, layer on layer, blend at four times the window's
// precision and come out with no bands. Dithering in each shape's own
// shader can't do this: under a few per cent of opacity the noise it may
// add before blending is too small to hide an 8-bit step.
//
// OpenGL 3.0 on Linux (functions looked up through SDL), WebGL 2 in the
// browser and OpenGL ES 3 on Android (called directly). Include it after
// the GL headers.
#pragma once

#if defined(__EMSCRIPTEN__) || defined(__ANDROID__)
#define FW_GLES 1
#endif

namespace fw {

#ifdef FW_GLES
#define FW_GL_NEW(name, NAME) decltype(&gl##name)
#else
#define FW_GL_NEW(name, NAME) PFNGL##NAME##PROC
#endif
#define FW_GL_OLD(name, NAME) decltype(&gl##name)

// Every function used: the old ones every GL has, then newer ones.
#define FW_GL_FUNCS(X, Y)                                                                                        \
    X(GenTextures, GENTEXTURES) X(BindTexture, BINDTEXTURE) X(TexImage2D, TEXIMAGE2D)                            \
    X(TexParameteri, TEXPARAMETERI) X(DeleteTextures, DELETETEXTURES) X(DrawArrays, DRAWARRAYS)                  \
    X(Disable, DISABLE) X(Viewport, VIEWPORT) X(GetIntegerv, GETINTEGERV)                                        \
    Y(ActiveTexture, ACTIVETEXTURE) Y(GenFramebuffers, GENFRAMEBUFFERS) Y(BindFramebuffer, BINDFRAMEBUFFER)      \
    Y(FramebufferTexture2D, FRAMEBUFFERTEXTURE2D) Y(CheckFramebufferStatus, CHECKFRAMEBUFFERSTATUS)              \
    Y(DeleteFramebuffers, DELETEFRAMEBUFFERS) Y(CreateShader, CREATESHADER) Y(ShaderSource, SHADERSOURCE)        \
    Y(CompileShader, COMPILESHADER) Y(GetShaderiv, GETSHADERIV) Y(DeleteShader, DELETESHADER)                    \
    Y(CreateProgram, CREATEPROGRAM) Y(AttachShader, ATTACHSHADER) Y(LinkProgram, LINKPROGRAM)                    \
    Y(GetProgramiv, GETPROGRAMIV) Y(UseProgram, USEPROGRAM) Y(GenVertexArrays, GENVERTEXARRAYS)                  \
    Y(BindVertexArray, BINDVERTEXARRAY)

class Present {
public:
    // Load looks up the GL functions (`get` is SDL_GL_GetProcAddress, or
    // null in the browser, where they're called directly).
    template <class Get>
    void Load(Get get) {
#ifdef FW_GLES
        (void)get;
#define FW_GL_SET(name, NAME) name##_ = &gl##name;
#else
#define FW_GL_SET(name, NAME) name##_ = reinterpret_cast<decltype(name##_)>(get("gl" #name));
#endif
        FW_GL_FUNCS(FW_GL_SET, FW_GL_SET)
#undef FW_GL_SET
#define FW_GL_CHECK(name, NAME) if (!name##_) failed_ = true;
        FW_GL_FUNCS(FW_GL_CHECK, FW_GL_CHECK)
#undef FW_GL_CHECK
    }

    // Begin binds the 10-bit texture to draw the frame into, sized w×h;
    // if it couldn't be made, the window stays bound and End does nothing.
    void Begin(int w, int h) {
        if (failed_ || w <= 0 || h <= 0) return;
        if (!program_ && !makeProgram()) return fail();
        if (w != w_ || h != h_) {
            GLint was = 0;
            GetIntegerv_(GL_TEXTURE_BINDING_2D, &was);
            if (!tex_) GenTextures_(1, &tex_);
            BindTexture_(GL_TEXTURE_2D, tex_);
            TexImage2D_(GL_TEXTURE_2D, 0, GL_RGB10_A2, w, h, 0, GL_RGBA, GL_UNSIGNED_INT_2_10_10_10_REV, nullptr);
            TexParameteri_(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            TexParameteri_(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            BindTexture_(GL_TEXTURE_2D, GLuint(was));
            if (!fbo_) GenFramebuffers_(1, &fbo_);
            BindFramebuffer_(GL_FRAMEBUFFER, fbo_);
            FramebufferTexture2D_(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex_, 0);
            const bool ok = CheckFramebufferStatus_(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
            BindFramebuffer_(GL_FRAMEBUFFER, 0);
            if (!ok) return fail();
            w_ = w, h_ = h;
        }
        BindFramebuffer_(GL_FRAMEBUFFER, fbo_);
        Viewport_(0, 0, w, h);
    }

    // End copies the frame to the window, dithered, and leaves the
    // window bound (for a screenshot to read).
    void End() {
        if (failed_ || !fbo_) return;
        BindFramebuffer_(GL_FRAMEBUFFER, 0);
        Viewport_(0, 0, w_, h_);
        Disable_(GL_BLEND);
        Disable_(GL_SCISSOR_TEST);
        UseProgram_(program_);
        ActiveTexture_(GL_TEXTURE0);
        BindTexture_(GL_TEXTURE_2D, tex_);
        BindVertexArray_(vao_);
        DrawArrays_(GL_TRIANGLES, 0, 3);
        BindVertexArray_(0);
        BindTexture_(GL_TEXTURE_2D, 0);
        UseProgram_(0);
    }

private:
    void fail() {
        failed_ = true;
        if (fbo_) {
            BindFramebuffer_(GL_FRAMEBUFFER, 0);
            DeleteFramebuffers_(1, &fbo_);
        }
        if (tex_) DeleteTextures_(1, &tex_);
        fbo_ = tex_ = 0;
    }

    GLuint compile(GLenum kind, const char* src) {
        GLuint s = CreateShader_(kind);
        ShaderSource_(s, 1, &src, nullptr);
        CompileShader_(s);
        GLint ok = 0;
        GetShaderiv_(s, GL_COMPILE_STATUS, &ok);
        if (!ok) {
            DeleteShader_(s);
            return 0;
        }
        return s;
    }

    bool makeProgram() {
#ifdef FW_GLES
#define FW_GL_HEAD "#version 300 es\nprecision highp float;\nprecision highp int;\nprecision highp sampler2D;\n"
#else
#define FW_GL_HEAD "#version 130\n"
#endif
        // One triangle over the whole window; each pixel is the texture's,
        // plus triangular noise of up to one 8-bit step either way (two
        // interleaved gradient noises), fixed to the pixel so it doesn't
        // crawl.
        static const char* vs = FW_GL_HEAD
            "void main() {\n"
            "    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));\n"
            "    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);\n"
            "}\n";
        static const char* fs = FW_GL_HEAD
            "uniform sampler2D frame;\n"
            "out vec4 colour;\n"
            "float ign(vec2 p) { return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715)))); }\n"
            "void main() {\n"
            "    vec2 p = floor(gl_FragCoord.xy);\n"
            "    vec3 c = texelFetch(frame, ivec2(p), 0).rgb;\n"
            "    float n = ign(p) + ign(p.yx + vec2(17.0, 59.0)) - 1.0;\n"
            "    colour = vec4(c + n / 255.0, 1.0);\n"
            "}\n";
#undef FW_GL_HEAD
        GLuint v = compile(GL_VERTEX_SHADER, vs), f = compile(GL_FRAGMENT_SHADER, fs);
        if (!v || !f) return false;
        program_ = CreateProgram_();
        AttachShader_(program_, v);
        AttachShader_(program_, f);
        LinkProgram_(program_);
        DeleteShader_(v);
        DeleteShader_(f);
        GLint ok = 0;
        GetProgramiv_(program_, GL_LINK_STATUS, &ok);
        if (!ok) return false;
        GenVertexArrays_(1, &vao_);
        return true;
    }

#define FW_GL_PTR_OLD(name, NAME) FW_GL_OLD(name, NAME) name##_ = nullptr;
#define FW_GL_PTR_NEW(name, NAME) FW_GL_NEW(name, NAME) name##_ = nullptr;
    FW_GL_FUNCS(FW_GL_PTR_OLD, FW_GL_PTR_NEW)
#undef FW_GL_PTR_OLD
#undef FW_GL_PTR_NEW

    GLuint fbo_ = 0, tex_ = 0, program_ = 0, vao_ = 0;
    int w_ = 0, h_ = 0;
    bool failed_ = false;
};

}  // namespace fw
