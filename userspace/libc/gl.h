#ifndef C_GL_H
#define C_GL_H

#include "__kos_c.h"
__KOS_BEGIN_C

// OpenGL for canvases, drawn by the Mac's GPU, with GLSL and HLSL shaders.
//
// It's the classic OpenGL 1.x API (glBegin/glEnd, vertex arrays, the
// matrix stack, textures, lights, fog), plus shaders written in GLSL
// (OpenGL's own shader language) or HLSL (Direct3D's).
// Drawing needs KOS's own QEMU (tools/qemu, with its kos-gl device): run
// KOS from KOS.app, or `make qemu` and then `make run-gui`.
// Elsewhere kgl_open fails.
//
//     canvas_t c;
//     canvas_open(&c, "Triangle", 640, 480);
//     if (kgl_open(&c) < 0) { printf("%s\n", kgl_error()); exit(1); }
//     for (;;) {
//         ... canvas_poll(&c, &e) ...
//         glClear(GL_COLOR_BUFFER_BIT);
//         glBegin(GL_TRIANGLES);
//         glColor3f(1, 0, 0); glVertex2f(-0.5f, -0.5f);
//         glColor3f(0, 1, 0); glVertex2f(0.5f, -0.5f);
//         glColor3f(0, 0, 1); glVertex2f(0, 0.5f);
//         glEnd();
//         kgl_swap();                  // shows the frame in the canvas
//     }
//
// ---- GLSL ----
//
// GLSL shaders are compiled by the Mac's OpenGL as GLSL 4.10 (the default
// if the source has no #version; 150 to 410 work). Make a program with
// OpenGL's glCreateShader, glShaderSource, glCompileShader,
// glCreateProgram, glAttachShader and glLinkProgram, or in one call with
// kgl_glsl_program. glUseProgram it, and every draw runs through it
// instead of the lights, fog and textures below.
//
// - Vertex inputs come one of two ways. As in modern OpenGL: buffers and
//   vertex array objects (glGenBuffers, glBufferData, glGenVertexArrays,
//   glVertexAttribPointer, glEnableVertexAttribArray), feeding inputs
//   declared with layout(location = 0 to 7). Or from glVertex, glColor,
//   glNormal and glTexCoord (or the old arrays): `in vec4 kos_position`
//   (w is 1 unless you give one), `in vec4 kos_color`, `in vec3
//   kos_normal` and `in vec2 kos_texcoord`, or layout(location = 0 to 3)
//   in that order. There's no glGetAttribLocation: give each input a
//   location.
// - The vertex shader's outputs and the fragment shader's inputs are
//   matched by name. Write gl_Position, and one `out vec4` color.
// - Uniforms are set with glGetUniformLocation and glUniform*; matrices
//   are column-major, as OpenGL's always are: kos_mvp * kos_position.
// - Declare uniform mat4 kos_mvp (projection * modelview), kos_modelview
//   or kos_projection and they're set from the matrix stack at each draw.
// - A sampler2D samples texture unit 0, or the unit given with
//   glUniform1i(glGetUniformLocation(p, "name"), unit).
// - Compile errors are in glGetShaderInfoLog (or kgl_error).
//
// See userspace/prog/glsl_demo.c.
//
// ---- HLSL ----
//
// kgl_hlsl_program compiles a vertex and a pixel shader (on the Mac, so
// the first compile takes a moment) into a program for glUseProgram.
// While it's in use, every draw runs through it instead of the lights,
// fog and textures below.
//
// - Vertex inputs come from glVertex, glColor, glNormal and glTexCoord
//   (or the arrays): semantics POSITION (float4: w is 1 unless you give
//   one), COLOR (float4), NORMAL (float3) and TEXCOORD0 (float2).
// - The vertex shader's output and the pixel shader's input are matched
//   by semantic, as in Direct3D. Output SV_Position, and SV_Target from
//   the pixel shader.
// - Globals (and cbuffer members) are uniforms: glGetUniformLocation(p,
//   "time") then glUniform1f(loc, t). A matrix given to glUniformMatrix4fv
//   is in OpenGL's column-major order; multiply with mul(m, v).
// - Declare float4x4 kos_mvp (projection * modelview), kos_modelview or
//   kos_projection and they're set from the matrix stack at each draw.
// - Texture2D t : register(t1) samples the texture bound to texture
//   unit 1 (glActiveTexture(GL_TEXTURE1), glBindTexture). Texture
//   coordinates (0, 0) are the first pixel given to glTexImage2D.
// - Clip space is OpenGL's: z goes from -w to w (Direct3D-style
//   projections, with 0 to w, still work).
//
// See userspace/prog/hlsl_demo.c.
//
// ---- what's here ----
//
// No geometry shaders. Buffer objects live in the program, and draws send
// their vertices each time. One context at a time (kgl_open), drawing to one canvas. Not here:
// display lists, glTexSubImage2D, line widths, point sizes, stencils and
// the texture matrix. Up to 4 lights (GL_LIGHT0-3), Gouraud-shaded,
// without attenuation or spotlights; glTexEnv is always GL_MODULATE.

__KOS_END_C
#include <stddef.h>
__KOS_BEGIN_C
__KOS_END_C
#include <stdint.h>
__KOS_BEGIN_C
__KOS_END_C
#include "canvas.h"
__KOS_BEGIN_C

typedef unsigned int GLenum;
typedef unsigned int GLbitfield;
typedef unsigned int GLuint;
typedef int GLint;
typedef int GLsizei;
typedef unsigned char GLboolean;
typedef unsigned char GLubyte;
typedef signed char GLbyte;
typedef unsigned short GLushort;
typedef short GLshort;
typedef float GLfloat;
typedef float GLclampf;
typedef double GLdouble;
typedef double GLclampd;
typedef void GLvoid;
typedef char GLchar;
typedef ptrdiff_t GLsizeiptr;
typedef ptrdiff_t GLintptr;

#define GL_FALSE 0
#define GL_TRUE 1

// glGetError
#define GL_NO_ERROR          0
#define GL_INVALID_ENUM      0x0500
#define GL_INVALID_VALUE     0x0501
#define GL_INVALID_OPERATION 0x0502
#define GL_STACK_OVERFLOW    0x0503
#define GL_STACK_UNDERFLOW   0x0504
#define GL_OUT_OF_MEMORY     0x0505

// glBegin and glDrawArrays
#define GL_POINTS         0x0000
#define GL_LINES          0x0001
#define GL_LINE_LOOP      0x0002
#define GL_LINE_STRIP     0x0003
#define GL_TRIANGLES      0x0004
#define GL_TRIANGLE_STRIP 0x0005
#define GL_TRIANGLE_FAN   0x0006
#define GL_QUADS          0x0007
#define GL_QUAD_STRIP     0x0008
#define GL_POLYGON        0x0009

// glClear
#define GL_DEPTH_BUFFER_BIT   0x00000100
#define GL_STENCIL_BUFFER_BIT 0x00000400
#define GL_COLOR_BUFFER_BIT   0x00004000

// glEnable
#define GL_CULL_FACE           0x0B44
#define GL_LIGHTING            0x0B50
#define GL_COLOR_MATERIAL      0x0B57
#define GL_FOG                 0x0B60
#define GL_DEPTH_TEST          0x0B71
#define GL_NORMALIZE           0x0BA1
#define GL_ALPHA_TEST          0x0BC0
#define GL_BLEND               0x0BE2
#define GL_SCISSOR_TEST        0x0C11
#define GL_TEXTURE_2D          0x0DE1
#define GL_POLYGON_OFFSET_FILL 0x8037
#define GL_RESCALE_NORMAL      0x803A
#define GL_LIGHT0              0x4000
#define GL_LIGHT1              0x4001
#define GL_LIGHT2              0x4002
#define GL_LIGHT3              0x4003

// glDepthFunc and glAlphaFunc
#define GL_NEVER    0x0200
#define GL_LESS     0x0201
#define GL_EQUAL    0x0202
#define GL_LEQUAL   0x0203
#define GL_GREATER  0x0204
#define GL_NOTEQUAL 0x0205
#define GL_GEQUAL   0x0206
#define GL_ALWAYS   0x0207

// glBlendFunc
#define GL_ZERO                0
#define GL_ONE                 1
#define GL_SRC_COLOR           0x0300
#define GL_ONE_MINUS_SRC_COLOR 0x0301
#define GL_SRC_ALPHA           0x0302
#define GL_ONE_MINUS_SRC_ALPHA 0x0303
#define GL_DST_ALPHA           0x0304
#define GL_ONE_MINUS_DST_ALPHA 0x0305
#define GL_DST_COLOR           0x0306
#define GL_ONE_MINUS_DST_COLOR 0x0307

// glCullFace and glFrontFace
#define GL_FRONT          0x0404
#define GL_BACK           0x0405
#define GL_FRONT_AND_BACK 0x0408
#define GL_CW             0x0900
#define GL_CCW            0x0901

// glMatrixMode
#define GL_MODELVIEW  0x1700
#define GL_PROJECTION 0x1701
#define GL_TEXTURE    0x1702

// glShadeModel
#define GL_FLAT   0x1D00
#define GL_SMOOTH 0x1D01

// Lights and materials
#define GL_AMBIENT               0x1200
#define GL_DIFFUSE               0x1201
#define GL_SPECULAR              0x1202
#define GL_POSITION              0x1203
#define GL_EMISSION              0x1600
#define GL_SHININESS             0x1601
#define GL_AMBIENT_AND_DIFFUSE   0x1602
#define GL_LIGHT_MODEL_AMBIENT   0x0B53

// Fog
#define GL_FOG_DENSITY 0x0B62
#define GL_FOG_START   0x0B63
#define GL_FOG_END     0x0B64
#define GL_FOG_MODE    0x0B65
#define GL_FOG_COLOR   0x0B66
#define GL_EXP         0x0800
#define GL_EXP2        0x0801
#define GL_LINEAR      0x2601

// Vertex arrays
#define GL_VERTEX_ARRAY        0x8074
#define GL_NORMAL_ARRAY        0x8075
#define GL_COLOR_ARRAY         0x8076
#define GL_TEXTURE_COORD_ARRAY 0x8078

// Types
#define GL_BYTE           0x1400
#define GL_UNSIGNED_BYTE  0x1401
#define GL_SHORT          0x1402
#define GL_UNSIGNED_SHORT 0x1403
#define GL_INT            0x1404
#define GL_UNSIGNED_INT   0x1405
#define GL_FLOAT          0x1406
#define GL_UNSIGNED_INT_8_8_8_8_REV 0x8367

// Textures
#define GL_RGB                  0x1907
#define GL_RGBA                 0x1908
#define GL_BGRA                 0x80E1
#define GL_NEAREST              0x2600
#define GL_NEAREST_MIPMAP_NEAREST 0x2700
#define GL_LINEAR_MIPMAP_NEAREST  0x2701
#define GL_NEAREST_MIPMAP_LINEAR  0x2702
#define GL_LINEAR_MIPMAP_LINEAR   0x2703
#define GL_TEXTURE_MAG_FILTER   0x2800
#define GL_TEXTURE_MIN_FILTER   0x2801
#define GL_TEXTURE_WRAP_S       0x2802
#define GL_TEXTURE_WRAP_T       0x2803
#define GL_REPEAT               0x2901
#define GL_CLAMP_TO_EDGE        0x812F
#define GL_MIRRORED_REPEAT      0x8370
#define GL_TEXTURE0             0x84C0
#define GL_TEXTURE1             0x84C1
#define GL_TEXTURE2             0x84C2
#define GL_TEXTURE3             0x84C3

// glGetString
#define GL_VENDOR     0x1F00
#define GL_RENDERER   0x1F01
#define GL_VERSION    0x1F02
#define GL_SHADING_LANGUAGE_VERSION 0x8B8C

// Buffer objects and glPolygonMode
#define GL_ARRAY_BUFFER         0x8892
#define GL_ELEMENT_ARRAY_BUFFER 0x8893
#define GL_STREAM_DRAW          0x88E0
#define GL_STATIC_DRAW          0x88E4
#define GL_DYNAMIC_DRAW         0x88E8
#define GL_POINT                0x1B00
#define GL_LINE                 0x1B01
#define GL_FILL                 0x1B02

// Shaders and programs
#define GL_FRAGMENT_SHADER      0x8B30
#define GL_VERTEX_SHADER        0x8B31
#define GL_SHADER_TYPE          0x8B4F
#define GL_DELETE_STATUS        0x8B80
#define GL_COMPILE_STATUS       0x8B81
#define GL_LINK_STATUS          0x8B82
#define GL_INFO_LOG_LENGTH      0x8B84
#define GL_ATTACHED_SHADERS     0x8B85
#define GL_SHADER_SOURCE_LENGTH 0x8B88

// ---- KOS ---------------------------------------------------------------------------

// 1 if this QEMU can draw for gl.h (it has the kos-gl device), else 0.
int kgl_available(void) __KOS_NOTHROW;

// Starts drawing into canvas c, which must stay open, with a context the
// canvas's size. Returns 0, or -1 (see kgl_error) if there's no GPU or
// it's in use by another context of this program.
int kgl_open(canvas_t* c) __KOS_NOTHROW;

// Sends what's been drawn to the GPU, waits for it, and shows the frame
// in the canvas (it calls canvas_present). Returns 0, or -1 (see
// kgl_error) if the GPU rejected something.
int kgl_swap(void) __KOS_NOTHROW;

// Ends drawing, freeing the context's textures and programs.
void kgl_close(void) __KOS_NOTHROW;

// Compiles HLSL into a program for glUseProgram: the vertex shader is the
// function vs_entry in vs_source, and the pixel shader ps_entry in
// ps_source (the same source twice is fine). Returns the program, or 0
// with the compiler's messages in kgl_error().
GLuint kgl_hlsl_program(const char* vs_source, const char* vs_entry, const char* ps_source, const char* ps_entry) __KOS_NOTHROW;

// Compiles and links GLSL into a program for glUseProgram, in one go.
// Returns the program, or 0 with OpenGL's messages in kgl_error().
GLuint kgl_glsl_program(const char* vs_source, const char* fs_source) __KOS_NOTHROW;

// Why the last kgl_ call failed (or the compiler's messages).
const char* kgl_error(void) __KOS_NOTHROW;

// ---- state ---------------------------------------------------------------------------
// As in OpenGL, calls don't return errors: a bad argument sets an error
// that glGetError returns, and the call does nothing. Everything here
// needs an open context (kgl_open). Drawing is queued, and reaches the
// GPU when kgl_swap (or glFlush) sends it.

// The first error since the last call (GL_INVALID_ENUM, GL_INVALID_VALUE,
// GL_INVALID_OPERATION, GL_STACK_OVERFLOW / _UNDERFLOW, GL_OUT_OF_MEMORY),
// or GL_NO_ERROR; reading it clears it.
GLenum glGetError(void) __KOS_NOTHROW;
// GL_VENDOR "KOS", GL_RENDERER, GL_VERSION ("1.5 KOS, with GLSL and HLSL")
// or GL_SHADING_LANGUAGE_VERSION ("4.10"); NULL for anything else.
const GLubyte* glGetString(GLenum name) __KOS_NOTHROW;
// Turns a feature on or off: GL_DEPTH_TEST, GL_CULL_FACE, GL_BLEND,
// GL_SCISSOR_TEST, GL_POLYGON_OFFSET_FILL, GL_LIGHTING, GL_LIGHT0-3,
// GL_COLOR_MATERIAL, GL_TEXTURE_2D, GL_FOG and GL_ALPHA_TEST. GL_NORMALIZE
// and GL_RESCALE_NORMAL are accepted and do nothing (normals are always
// normalized). All start off.
void glEnable(GLenum cap) __KOS_NOTHROW;
void glDisable(GLenum cap) __KOS_NOTHROW;
// Whether cap is on (GL_FALSE for one it doesn't know).
GLboolean glIsEnabled(GLenum cap) __KOS_NOTHROW;
// The color glClear fills with, each 0-1 (black to start with).
void glClearColor(GLclampf r, GLclampf g, GLclampf b, GLclampf a) __KOS_NOTHROW;
// The depth glClear fills with (1, the farthest, to start with).
void glClearDepth(GLclampd depth) __KOS_NOTHROW;
void glClearDepthf(GLclampf depth) __KOS_NOTHROW;
// Clears the color and/or depth buffers (GL_COLOR_BUFFER_BIT |
// GL_DEPTH_BUFFER_BIT), within the scissor box if that's on.
void glClear(GLbitfield mask) __KOS_NOTHROW;
// The part of the canvas drawing maps to, from its bottom-left corner as
// in OpenGL (the whole canvas to start with).
void glViewport(GLint x, GLint y, GLsizei width, GLsizei height) __KOS_NOTHROW;
// With GL_SCISSOR_TEST on, drawing and glClear only touch this rectangle
// (from the bottom-left corner).
void glScissor(GLint x, GLint y, GLsizei width, GLsizei height) __KOS_NOTHROW;
// How GL_BLEND mixes a new color with what's there: the usual
// transparency is glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA).
void glBlendFunc(GLenum src, GLenum dst) __KOS_NOTHROW;
// When GL_DEPTH_TEST lets a pixel through, comparing its depth with
// what's there (GL_LESS to start with).
void glDepthFunc(GLenum func) __KOS_NOTHROW;
// Whether drawing writes the depth buffer (GL_TRUE to start with).
void glDepthMask(GLboolean flag) __KOS_NOTHROW;
// Which color channels drawing writes (all to start with).
void glColorMask(GLboolean r, GLboolean g, GLboolean b, GLboolean a) __KOS_NOTHROW;
// Which side GL_CULL_FACE skips (GL_BACK to start with).
void glCullFace(GLenum mode) __KOS_NOTHROW;
// Which winding is the front: GL_CCW (counter-clockwise, to start with)
// or GL_CW.
void glFrontFace(GLenum mode) __KOS_NOTHROW;
// With GL_POLYGON_OFFSET_FILL on, pushes polygons' depths back by
// factor * their slope + units, so lines or decals drawn on them win.
void glPolygonOffset(GLfloat factor, GLfloat units) __KOS_NOTHROW;
// With GL_ALPHA_TEST on, pixels whose alpha doesn't pass func against ref
// aren't drawn (for cut-out textures: GL_GREATER, 0.5).
void glAlphaFunc(GLenum func, GLclampf ref) __KOS_NOTHROW;
// Shading is always smooth; these do nothing.
void glShadeModel(GLenum mode) __KOS_NOTHROW;
void glHint(GLenum target, GLenum mode) __KOS_NOTHROW;
// Send what's been drawn to the GPU; kgl_swap does this too. glFinish is
// the same: the frame isn't shown until kgl_swap either way.
void glFlush(void) __KOS_NOTHROW;
void glFinish(void) __KOS_NOTHROW;

// ---- matrices ------------------------------------------------------------------------
// The fixed-function pipeline's matrices, column-major as in OpenGL; a
// shader gets them as kos_mvp, kos_modelview and kos_projection. Each
// call changes the current matrix (glMatrixMode), multiplying the new
// transform on the right, so the last one given is applied first.

// Which matrix the calls below change: GL_MODELVIEW (to start with),
// GL_PROJECTION or GL_TEXTURE (accepted, but the texture matrix isn't
// used).
void glMatrixMode(GLenum mode) __KOS_NOTHROW;
// Makes the current matrix the identity.
void glLoadIdentity(void) __KOS_NOTHROW;
// Replaces the current matrix with m (16 floats, column by column).
void glLoadMatrixf(const GLfloat* m) __KOS_NOTHROW;
// Multiplies the current matrix by m.
void glMultMatrixf(const GLfloat* m) __KOS_NOTHROW;
// Saves / restores the current matrix: the modelview stack is 32 deep,
// the projection one 4 (GL_STACK_OVERFLOW / _UNDERFLOW past them). The
// texture matrix has no stack.
void glPushMatrix(void) __KOS_NOTHROW;
void glPopMatrix(void) __KOS_NOTHROW;
// Moves by (x, y, z).
void glTranslatef(GLfloat x, GLfloat y, GLfloat z) __KOS_NOTHROW;
// Turns by `degrees` around the axis (x, y, z), counter-clockwise looking
// down the axis towards the origin.
void glRotatef(GLfloat degrees, GLfloat x, GLfloat y, GLfloat z) __KOS_NOTHROW;
// Scales by x, y and z along each axis.
void glScalef(GLfloat x, GLfloat y, GLfloat z) __KOS_NOTHROW;
// A parallel projection of the box left..right, bottom..top, -near..-far.
void glOrtho(GLdouble left, GLdouble right, GLdouble bottom, GLdouble top, GLdouble near, GLdouble far) __KOS_NOTHROW;
// A perspective projection whose near plane spans left..right and
// bottom..top, at distance near (> 0); nothing beyond far is drawn.
void glFrustum(GLdouble left, GLdouble right, GLdouble bottom, GLdouble top, GLdouble near, GLdouble far) __KOS_NOTHROW;
// GLU's: a perspective projection fovy_degrees tall, aspect (width /
// height) wide.
void gluPerspective(GLdouble fovy_degrees, GLdouble aspect, GLdouble near, GLdouble far) __KOS_NOTHROW;
// GLU's: puts the eye at eye_*, looking at at_*, with up_* pointing up.
void gluLookAt(GLdouble eye_x, GLdouble eye_y, GLdouble eye_z, GLdouble at_x, GLdouble at_y, GLdouble at_z,
               GLdouble up_x, GLdouble up_y, GLdouble up_z) __KOS_NOTHROW;
// GLU's: glOrtho with near -1 and far 1, for 2D.
void gluOrtho2D(GLdouble left, GLdouble right, GLdouble bottom, GLdouble top) __KOS_NOTHROW;

// ---- vertices ------------------------------------------------------------------------

// Between glBegin(mode) and glEnd, each glVertex adds a vertex with the
// color, normal and texture coordinate set last. mode is one of GL_POINTS
// to GL_POLYGON (quads and polygons are split into triangles). glEnd
// queues the shape. glBegin twice, or glEnd without one, is
// GL_INVALID_OPERATION.
void glBegin(GLenum mode) __KOS_NOTHROW;
void glEnd(void) __KOS_NOTHROW;
// A vertex at (x, y[, z[, w]]): z is 0 and w 1 if not given; the fv forms
// read 2 or 3 floats.
void glVertex2f(GLfloat x, GLfloat y) __KOS_NOTHROW;
void glVertex3f(GLfloat x, GLfloat y, GLfloat z) __KOS_NOTHROW;
void glVertex4f(GLfloat x, GLfloat y, GLfloat z, GLfloat w) __KOS_NOTHROW;
void glVertex2fv(const GLfloat* v) __KOS_NOTHROW;
void glVertex3fv(const GLfloat* v) __KOS_NOTHROW;
// The color for the vertices after: floats 0-1, or bytes 0-255; alpha is
// 1 (255) if not given. White to start with.
void glColor3f(GLfloat r, GLfloat g, GLfloat b) __KOS_NOTHROW;
void glColor4f(GLfloat r, GLfloat g, GLfloat b, GLfloat a) __KOS_NOTHROW;
void glColor3ub(GLubyte r, GLubyte g, GLubyte b) __KOS_NOTHROW;
void glColor4ub(GLubyte r, GLubyte g, GLubyte b, GLubyte a) __KOS_NOTHROW;
void glColor3fv(const GLfloat* v) __KOS_NOTHROW;
void glColor4fv(const GLfloat* v) __KOS_NOTHROW;
// The normal (the direction the surface faces, for lighting) for the
// vertices after: (0, 0, 1) to start with.
void glNormal3f(GLfloat x, GLfloat y, GLfloat z) __KOS_NOTHROW;
void glNormal3fv(const GLfloat* v) __KOS_NOTHROW;
// The texture coordinate for the vertices after: (0, 0) is the first
// pixel given to glTexImage2D, (1, 1) the last.
void glTexCoord2f(GLfloat s, GLfloat t) __KOS_NOTHROW;
void glTexCoord2fv(const GLfloat* v) __KOS_NOTHROW;

// Arrays, OpenGL 1.1's: enable one with glEnableClientState
// (GL_VERTEX_ARRAY, GL_COLOR_ARRAY, GL_NORMAL_ARRAY,
// GL_TEXTURE_COORD_ARRAY), point at it with its gl*Pointer, then draw
// with glDrawArrays or glDrawElements. size is the floats per vertex
// (2-4; normals are always 3); stride the bytes from one vertex's to the
// next (0: packed). Positions, normals and texture coordinates are
// GL_FLOAT; colors GL_FLOAT or GL_UNSIGNED_BYTE. The arrays are read when
// you draw, so keep them alive until then.
void glEnableClientState(GLenum array) __KOS_NOTHROW;
void glDisableClientState(GLenum array) __KOS_NOTHROW;
void glVertexPointer(GLint size, GLenum type, GLsizei stride, const GLvoid* pointer) __KOS_NOTHROW;
void glColorPointer(GLint size, GLenum type, GLsizei stride, const GLvoid* pointer) __KOS_NOTHROW;
void glNormalPointer(GLenum type, GLsizei stride, const GLvoid* pointer) __KOS_NOTHROW;
void glTexCoordPointer(GLint size, GLenum type, GLsizei stride, const GLvoid* pointer) __KOS_NOTHROW;
// glDrawArrays draws count vertices from index first; glDrawElements the
// count vertices whose indices (GL_UNSIGNED_BYTE, _SHORT or _INT) it's
// given. With any glVertexAttribPointer array enabled, these draw from
// those (GL_POINTS to GL_TRIANGLE_FAN, as in modern OpenGL); else from
// the arrays above. With a GL_ELEMENT_ARRAY_BUFFER bound, glDrawElements'
// indices is an offset into it.
void glDrawArrays(GLenum mode, GLint first, GLsizei count) __KOS_NOTHROW;
void glDrawElements(GLenum mode, GLsizei count, GLenum type, const GLvoid* indices) __KOS_NOTHROW;

// Buffer objects and vertex array objects, as in modern OpenGL, for
// shaders' inputs at locations 0 to 7. Attributes may be any of GL_FLOAT,
// GL_(UNSIGNED_)BYTE, _SHORT and _INT (normalized or not), and reach the
// shaders as floats. Vertex array object 0 works too. Buffers are kept in
// the program's memory, not on the GPU: a draw sends what it uses.

// Makes n new buffer names into buffers.
void glGenBuffers(GLsizei n, GLuint* buffers) __KOS_NOTHROW;
// Frees buffers (and unbinds them); 0 and unknown names are skipped.
void glDeleteBuffers(GLsizei n, const GLuint* buffers) __KOS_NOTHROW;
// Binds buffer to GL_ARRAY_BUFFER or GL_ELEMENT_ARRAY_BUFFER (0 unbinds).
// The element binding belongs to the bound vertex array object.
void glBindBuffer(GLenum target, GLuint buffer) __KOS_NOTHROW;
// Gives the buffer bound to target a copy of size bytes of data (zeros if
// data is NULL), replacing what it had. usage is ignored.
void glBufferData(GLenum target, GLsizeiptr size, const GLvoid* data, GLenum usage) __KOS_NOTHROW;
// Overwrites size bytes of the bound buffer at offset (which must fit in
// it: GL_INVALID_VALUE otherwise).
void glBufferSubData(GLenum target, GLintptr offset, GLsizeiptr size, const GLvoid* data) __KOS_NOTHROW;
// Makes / frees vertex array objects, which hold the glVertexAttribPointer
// settings and the element buffer binding.
void glGenVertexArrays(GLsizei n, GLuint* arrays) __KOS_NOTHROW;
void glDeleteVertexArrays(GLsizei n, const GLuint* arrays) __KOS_NOTHROW;
// Makes array (0: the default one) the one the calls here change and
// draws use.
void glBindVertexArray(GLuint array) __KOS_NOTHROW;
// Shader input `index` (0-7) reads size (1-4) values of type per vertex,
// stride bytes apart (0: packed), from the GL_ARRAY_BUFFER bound now at
// byte offset pointer (or, with none bound, from the program's memory at
// pointer). normalized makes integers 0-1 (or -1-1) floats.
void glVertexAttribPointer(GLuint index, GLint size, GLenum type, GLboolean normalized, GLsizei stride,
                           const GLvoid* pointer) __KOS_NOTHROW;
// Whether draws read input index from its array.
void glEnableVertexAttribArray(GLuint index) __KOS_NOTHROW;
void glDisableVertexAttribArray(GLuint index) __KOS_NOTHROW;

// Draws polygons filled, as outlines or as points at their corners: face
// must be GL_FRONT_AND_BACK; mode GL_FILL (to start with), GL_LINE or
// GL_POINT.
void glPolygonMode(GLenum face, GLenum mode) __KOS_NOTHROW;

// ---- textures --------------------------------------------------------------------------
// There are 8 texture units (GL_TEXTURE0 + 0-7); the fixed-function
// pipeline uses unit 0's texture when GL_TEXTURE_2D is on. Textures live
// on the GPU, freed by glDeleteTextures or kgl_close.

// Makes n new texture names into textures.
void glGenTextures(GLsizei n, GLuint* textures) __KOS_NOTHROW;
// Frees textures, unbinding them from any unit; 0 is skipped.
void glDeleteTextures(GLsizei n, const GLuint* textures) __KOS_NOTHROW;
// Which unit glBindTexture (and the glTex* calls) work on: GL_TEXTURE0
// to start with.
void glActiveTexture(GLenum unit) __KOS_NOTHROW;
// Binds texture to the active unit; target must be GL_TEXTURE_2D.
void glBindTexture(GLenum target, GLuint texture) __KOS_NOTHROW;
// Gives the bound texture width x height pixels (level must be 0: other
// levels are ignored, and glGenerateMipmap makes them; border must be 0;
// internal_format is ignored).
// Formats: GL_RGBA or GL_RGB with GL_UNSIGNED_BYTE (bytes R, G, B[, A]),
// or GL_BGRA with GL_UNSIGNED_INT_8_8_8_8_REV (uint32_t 0xAARRGGBB, like
// rgb() but with alpha). Rows go top to bottom. Up to 4096 x 4096.
void glTexImage2D(GLenum target, GLint level, GLint internal_format, GLsizei width, GLsizei height,
                  GLint border, GLenum format, GLenum type, const GLvoid* pixels) __KOS_NOTHROW;
// Sets the bound texture's GL_TEXTURE_MIN_FILTER / _MAG_FILTER
// (GL_NEAREST, GL_LINEAR, or for min the *_MIPMAP_* ones) or
// GL_TEXTURE_WRAP_S / _T (GL_REPEAT, GL_CLAMP_TO_EDGE,
// GL_MIRRORED_REPEAT). Textures start GL_LINEAR, without mipmaps, and
// GL_REPEAT.
void glTexParameteri(GLenum target, GLenum pname, GLint value) __KOS_NOTHROW;
// Makes the bound texture's smaller versions, for the *_MIPMAP_* filters.
void glGenerateMipmap(GLenum target) __KOS_NOTHROW;

// ---- lights, materials and fog -----------------------------------------------------------
// For the fixed-function pipeline (not used while a program is in use).

// Sets light (GL_LIGHT0-3)'s GL_AMBIENT, GL_DIFFUSE or GL_SPECULAR color
// (4 floats) or GL_POSITION (x, y, z, w: w 0 for a direction, like the
// sun, 1 for a point). The position goes through the modelview matrix as
// it is now, as in OpenGL.
void glLightfv(GLenum light, GLenum pname, const GLfloat* params) __KOS_NOTHROW;
// GL_LIGHT_MODEL_AMBIENT: light that reaches everything (4 floats).
void glLightModelfv(GLenum pname, const GLfloat* params) __KOS_NOTHROW;
// Sets the material's GL_AMBIENT, GL_DIFFUSE, GL_AMBIENT_AND_DIFFUSE,
// GL_SPECULAR or GL_EMISSION color (4 floats), or GL_SHININESS (0-128).
// One material for both sides: face is ignored.
void glMaterialfv(GLenum face, GLenum pname, const GLfloat* params) __KOS_NOTHROW;
void glMaterialf(GLenum face, GLenum pname, GLfloat param) __KOS_NOTHROW;
// glColorMaterial's settings are fixed: with GL_COLOR_MATERIAL enabled,
// glColor sets the ambient and diffuse colors.
void glColorMaterial(GLenum face, GLenum mode) __KOS_NOTHROW;
// Fog, with GL_FOG on: GL_FOG_MODE (GL_LINEAR, GL_EXP or GL_EXP2),
// GL_FOG_START and GL_FOG_END (for linear), GL_FOG_DENSITY (for the
// exponential ones), and with glFogfv GL_FOG_COLOR (4 floats).
void glFogi(GLenum pname, GLint param) __KOS_NOTHROW;
void glFogf(GLenum pname, GLfloat param) __KOS_NOTHROW;
void glFogfv(GLenum pname, const GLfloat* params) __KOS_NOTHROW;

// ---- programs (see GLSL and HLSL at the top) ------------------------------------------------
// GLSL the OpenGL way: make shaders, compile them, attach them to a
// program and link it (kgl_glsl_program does it all in one go). Up to 32
// shaders and 32 programs at once.

// A new shader, GL_VERTEX_SHADER or GL_FRAGMENT_SHADER; 0 if there are 32
// already.
GLuint glCreateShader(GLenum type) __KOS_NOTHROW;
// Frees a shader. Programs it's attached to keep their copy of its source.
void glDeleteShader(GLuint shader) __KOS_NOTHROW;
// Sets the shader's source: the count strings joined, each length[i]
// bytes long (or NUL-terminated if length or length[i] is NULL / < 0).
void glShaderSource(GLuint shader, GLsizei count, const GLchar* const* string, const GLint* length) __KOS_NOTHROW;
// Compiles the shader on the host, to check it: GL_COMPILE_STATUS and the
// info log say how it went. (Linking compiles it again, with its partner.)
void glCompileShader(GLuint shader) __KOS_NOTHROW;
// A shader's GL_COMPILE_STATUS, GL_SHADER_TYPE, GL_INFO_LOG_LENGTH (with
// the NUL), GL_SHADER_SOURCE_LENGTH or GL_DELETE_STATUS (always false),
// into *params.
void glGetShaderiv(GLuint shader, GLenum pname, GLint* params) __KOS_NOTHROW;
// Copies the shader's compile messages into log (max bytes, NUL-
// terminated); *length, if not NULL, gets their length without the NUL.
void glGetShaderInfoLog(GLuint shader, GLsizei max, GLsizei* length, GLchar* log) __KOS_NOTHROW;
// A new, empty program; 0 if there are 32 already.
GLuint glCreateProgram(void) __KOS_NOTHROW;
// glAttachShader takes a copy of the shader's source as it is then. One
// vertex and one fragment shader per program (a second of either is
// GL_INVALID_OPERATION).
void glAttachShader(GLuint program, GLuint shader) __KOS_NOTHROW;
// Takes the program's copy of a shader of that shader's type (vertex or
// fragment) out of it.
void glDetachShader(GLuint program, GLuint shader) __KOS_NOTHROW;
// Compiles and links the program's two shaders on the host:
// GL_LINK_STATUS and the info log say how it went.
void glLinkProgram(GLuint program) __KOS_NOTHROW;
// A program's GL_LINK_STATUS, GL_ATTACHED_SHADERS, GL_INFO_LOG_LENGTH or
// GL_DELETE_STATUS (always false), into *params.
void glGetProgramiv(GLuint program, GLenum pname, GLint* params) __KOS_NOTHROW;
// As glGetShaderInfoLog, for the link messages.
void glGetProgramInfoLog(GLuint program, GLsizei max, GLsizei* length, GLchar* log) __KOS_NOTHROW;

// Draws through program from now on (a GLSL or HLSL one); 0 goes back to
// the fixed-function pipeline.
void glUseProgram(GLuint program) __KOS_NOTHROW;
// Frees a program (0 is skipped); if it's in use, back to fixed-function.
void glDeleteProgram(GLuint program) __KOS_NOTHROW;
// A location for the uniform called name in program, for glUniform*. It
// isn't checked against the shader's uniforms: setting a name the shader
// doesn't have does nothing. -1 for program 0, a name over 63 bytes, or
// once 256 names have been handed out.
GLint glGetUniformLocation(GLuint program, const char* name) __KOS_NOTHROW;
// Set a uniform of the program in use (glUseProgram) at `location`: 1-4
// floats or ints, or arrays of count of them with the v forms. Location
// -1 is ignored; with no program in use, GL_INVALID_OPERATION.
void glUniform1f(GLint location, GLfloat x) __KOS_NOTHROW;
void glUniform2f(GLint location, GLfloat x, GLfloat y) __KOS_NOTHROW;
void glUniform3f(GLint location, GLfloat x, GLfloat y, GLfloat z) __KOS_NOTHROW;
void glUniform4f(GLint location, GLfloat x, GLfloat y, GLfloat z, GLfloat w) __KOS_NOTHROW;
void glUniform1i(GLint location, GLint x) __KOS_NOTHROW;
void glUniform2i(GLint location, GLint x, GLint y) __KOS_NOTHROW;
void glUniform3i(GLint location, GLint x, GLint y, GLint z) __KOS_NOTHROW;
void glUniform4i(GLint location, GLint x, GLint y, GLint z, GLint w) __KOS_NOTHROW;
void glUniform1fv(GLint location, GLsizei count, const GLfloat* v) __KOS_NOTHROW;
void glUniform2fv(GLint location, GLsizei count, const GLfloat* v) __KOS_NOTHROW;
void glUniform3fv(GLint location, GLsizei count, const GLfloat* v) __KOS_NOTHROW;
void glUniform4fv(GLint location, GLsizei count, const GLfloat* v) __KOS_NOTHROW;
void glUniform1iv(GLint location, GLsizei count, const GLint* v) __KOS_NOTHROW;
// count 3x3 / 4x4 matrices, column-major (row-major if transpose).
void glUniformMatrix3fv(GLint location, GLsizei count, GLboolean transpose, const GLfloat* m) __KOS_NOTHROW;
void glUniformMatrix4fv(GLint location, GLsizei count, GLboolean transpose, const GLfloat* m) __KOS_NOTHROW;

__KOS_END_C
#endif //C_GL_H
