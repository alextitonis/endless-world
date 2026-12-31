// Window, input and OpenGL 3.3 drawing for the game. Everything else is in Blood.
// World units are map tiles. x is east, y is up, z is south.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <GL/gl.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Ask laptops with two graphics cards for the fast one.
__declspec(dllexport) DWORD NvOptimusEnablement = 1;
__declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 1;

typedef struct { float eye[3], yaw, pitch, time, fov, fog; float sky[3], horizon[3], sun[3], light[3]; } GfxView;
typedef struct { int32_t quit, forward, side, run, jump, focused, width, height; float turn, tilt; } GfxInput;

#define GL_FUNCS(X) \
 X(GLuint, CreateShader, (GLenum)) X(void, ShaderSource, (GLuint, GLsizei, const char *const *, const GLint *)) X(void, CompileShader, (GLuint)) \
 X(void, GetShaderiv, (GLuint, GLenum, GLint *)) X(void, GetShaderInfoLog, (GLuint, GLsizei, GLsizei *, char *)) X(GLuint, CreateProgram, (void)) \
 X(void, AttachShader, (GLuint, GLuint)) X(void, LinkProgram, (GLuint)) X(void, GetProgramiv, (GLuint, GLenum, GLint *)) \
 X(void, GetProgramInfoLog, (GLuint, GLsizei, GLsizei *, char *)) X(void, UseProgram, (GLuint)) X(GLint, GetUniformLocation, (GLuint, const char *)) \
 X(void, Uniform1i, (GLint, GLint)) X(void, Uniform1f, (GLint, GLfloat)) X(void, Uniform2f, (GLint, GLfloat, GLfloat)) \
 X(void, Uniform3f, (GLint, GLfloat, GLfloat, GLfloat)) X(void, Uniform4f, (GLint, GLfloat, GLfloat, GLfloat, GLfloat)) \
 X(void, UniformMatrix4fv, (GLint, GLsizei, GLboolean, const GLfloat *)) X(void, GenVertexArrays, (GLsizei, GLuint *)) X(void, BindVertexArray, (GLuint)) \
 X(void, GenBuffers, (GLsizei, GLuint *)) X(void, BindBuffer, (GLenum, GLuint)) X(void, BufferData, (GLenum, ptrdiff_t, const void *, GLenum)) \
 X(void, EnableVertexAttribArray, (GLuint)) X(void, VertexAttribPointer, (GLuint, GLint, GLenum, GLboolean, GLsizei, const void *)) \
 X(void, ActiveTexture, (GLenum)) X(void, GenFramebuffers, (GLsizei, GLuint *)) X(void, BindFramebuffer, (GLenum, GLuint)) \
 X(void, FramebufferTexture2D, (GLenum, GLenum, GLenum, GLuint, GLint)) X(void, GenRenderbuffers, (GLsizei, GLuint *)) X(void, BindRenderbuffer, (GLenum, GLuint)) \
 X(void, RenderbufferStorageMultisample, (GLenum, GLsizei, GLenum, GLsizei, GLsizei)) X(void, FramebufferRenderbuffer, (GLenum, GLenum, GLenum, GLuint)) \
 X(void, BlitFramebuffer, (GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum)) X(GLenum, CheckFramebufferStatus, (GLenum))
#define X(r, n, a) typedef r(APIENTRY *PFN_##n) a; static PFN_##n gl##n;
GL_FUNCS(X)
#undef X
enum { VERT = 0x8B31, FRAG = 0x8B30, COMPILED = 0x8B81, LINKED = 0x8B82, ARRAY = 0x8892, STATIC = 0x88E4, STREAM = 0x88E0, TEX0 = 0x84C0,
       FBO = 0x8D40, FBO_READ = 0x8CA8, FBO_DRAW = 0x8CA9, COLOR0 = 0x8CE0, DEPTH_AT = 0x8D00, RBO = 0x8D41, RGBA16F = 0x881A, DEPTH24 = 0x81A6,
       CLAMP = 0x812F, CMP_MODE = 0x884C, CMP_REF = 0x884E, COMPLETE = 0x8CD5 };

#define MESHES 4096
#define DRAWS 1024
#define SHADOW 2048
static HWND win; static HDC dc; static int W, H, hidden;
static struct { GLuint vao, vbo; int count; } mesh[MESHES];
static struct { int slot; float x, y, z, yaw, scale; } draws[DRAWS]; static int ndraws;
static GLuint p_world, p_shadow, p_sky, p_blur, p_final, p_hud;
static GLuint shadow_fbo, shadow_tex, ms_fbo, ms_col, ms_dep, hdr_fbo, hdr_tex, blur_fbo[2], blur_tex[2], out_fbo, out_tex, empty_vao, hud_vao, hud_vbo, font_tex;
static float glyph_w[96]; static float hud[60000]; static int nhud;
#define FONT_CELL 64

#define NOISE "float hash(vec2 p){p=fract(p*vec2(123.34,345.45));p+=dot(p,p+34.345);return fract(p.x*p.y);}\n" \
 "float noise(vec2 p){vec2 i=floor(p),f=fract(p);f=f*f*(3.-2.*f);return mix(mix(hash(i),hash(i+vec2(1,0)),f.x),mix(hash(i+vec2(0,1)),hash(i+vec2(1,1)),f.x),f.y);}\n"
#define SKYFN "uniform vec3 sky,horizon,sun,sundir;uniform float time;\n" \
 "vec3 heaven(vec3 d){float h=max(d.y,0.);vec3 c=mix(horizon,sky,pow(h,.5));float s=max(dot(d,sundir),0.);c+=sun*(pow(s,8.)*.12+pow(s,64.)*.2);return c;}\n"
#define FULL "#version 330\nout vec2 uv;void main(){uv=vec2((gl_VertexID<<1)&2,gl_VertexID&2);gl_Position=vec4(uv*2.-1.,0.,1.);}"
#define PLACE "layout(location=0)in vec3 pos;layout(location=1)in vec3 nrm;layout(location=2)in vec3 col;layout(location=3)in float mat;\n" \
 "uniform vec4 place;uniform vec2 rot;uniform float time;\n" \
 "vec3 where(){vec3 p=pos*place.w;p=vec3(p.x*rot.x-p.z*rot.y,p.y,p.x*rot.y+p.z*rot.x)+place.xyz;\n" \
 "if(mat==1.){float a=max(pos.y,0.)*.05;p.x+=sin(time*1.7+p.x*.8+p.z*.5)*a;p.z+=cos(time*1.3+p.z*.7)*a;}\n" \
 "if(mat==2.)p.y+=sin(time*1.6+p.x*2.+p.z*1.3)*.025;return p;}\n"

static const char *VS_WORLD = "#version 330\n" PLACE "uniform mat4 vp,svp;out vec3 wp,n,c;out vec4 sp;flat out float m;\n"
 "void main(){wp=where();n=vec3(nrm.x*rot.x-nrm.z*rot.y,nrm.y,nrm.x*rot.y+nrm.z*rot.x);c=col;m=mat;sp=svp*vec4(wp+n*.03,1.);gl_Position=vp*vec4(wp,1.);}";
static const char *FS_WORLD = "#version 330\n" NOISE SKYFN "in vec3 wp,n,c;in vec4 sp;flat in float m;out vec4 o;uniform vec3 eye,light;uniform float fog;uniform sampler2DShadow shadow;\n"
 "float lit(){vec3 p=sp.xyz*.5+.5;if(p.z>1.||p.x<0.||p.y<0.||p.x>1.||p.y>1.)return 1.;float s=0.;for(int x=-1;x<=1;x++)for(int y=-1;y<=1;y++)s+=texture(shadow,vec3(p.xy+vec2(x,y)/2048.,p.z-.0012));\n"
 "vec2 e=abs(p.xy-.5)*2.;return mix(s/9.,1.,smoothstep(.8,1.,max(e.x,e.y)));}\n"
 "void main(){vec3 N=normalize(n),V=normalize(eye-wp);float dist=length(eye-wp);\n"
 "if(m==4.){float f=noise(wp.zy*1.5+vec2(time*.4,-time*.6))+noise(wp.zy*4.-time*.5)*.5;if(hash(gl_FragCoord.xy+fract(time))>f*.75)discard;o=vec4(c*1.5,1.);return;}\n"
 "vec3 base=c;if(m!=3.)base*=.86+.18*noise(wp.xz*1.7+wp.y)+.1*noise(wp.xz*9.+wp.y*7.);\n"
 "if(m==2.){vec2 q=wp.xz;float a=noise(q*2.+time*.6)-noise(q*2.+vec2(.15,0)+time*.6),b=noise(q*2.-time*.4)-noise(q*2.+vec2(0,.15)-time*.4);N=normalize(vec3(a*1.2,1.,b*1.2));}\n"
 "float d=max(dot(N,sundir),0.)*lit();vec3 amb=mix(horizon*.45+c*.05,sky*.75+.12,N.y*.5+.5);\n"
 "vec3 col=base*(light*d*1.25+amb*.85);\n"
 "if(m==1.)col+=base*light*pow(max(dot(-V,sundir),0.),3.)*.35;\n"
 "if(m==2.){float fr=pow(1.-max(dot(N,V),0.),3.);col=mix(col,heaven(reflect(-V,N)),.18+.6*fr)+sun*pow(max(dot(reflect(-V,N),sundir),0.),120.)*2.*d;}\n"
 "if(m==3.)col=c*(1.9+.3*sin(time*2.5+wp.x+wp.z));\n"
 "float f=1.-exp(-pow(dist*fog,1.6));o=vec4(mix(col,heaven(vec3(-V.x,max(-V.y,0.),-V.z)),f),1.);}";
static const char *VS_SHADOW = "#version 330\n" PLACE "uniform mat4 svp;flat out float m;void main(){m=mat;gl_Position=svp*vec4(where(),1.);}";
static const char *FS_SHADOW = "#version 330\nflat in float m;void main(){if(m>1.5)discard;}";
static const char *FS_SKY = "#version 330\n" NOISE SKYFN "in vec2 uv;out vec4 o;uniform vec3 fwd,right,up;uniform vec2 lens;\n"
 "void main(){vec3 d=normalize(fwd+right*(uv.x*2.-1.)*lens.x+up*(uv.y*2.-1.)*lens.y);vec3 c=heaven(d);\n"
 "c+=sun*smoothstep(.9993,.9997,dot(d,sundir))*6.;\n"
 "if(d.y>.02){vec2 p=d.xz/(d.y+.12)*1.3+time*.012;float n=noise(p)*.5+noise(p*2.1)*.28+noise(p*4.3)*.15+noise(p*9.)*.07;\n"
 "float k=smoothstep(.5,.8,n)*smoothstep(.02,.25,d.y);float day=min(dot(horizon,vec3(.33))*2.2,1.);c=mix(c,mix(horizon,vec3(1.),.45*day)*(.5+.5*day)+sun*.15,k*.65);\n"
 "vec2 g=d.xz/(d.y+.35)*90.;float st=hash(floor(g));c+=vec3(.9,.95,1.)*step(.994,st)*smoothstep(.45,.1,length(fract(g)-.5))*max(1.-day*3.,0.)*(1.-k)*smoothstep(.02,.3,d.y);}o=vec4(c,1.);}";
static const char *FS_BLUR = "#version 330\nin vec2 uv;out vec4 o;uniform sampler2D t;uniform vec2 dir;uniform float cut;\n"
 "void main(){vec3 s=vec3(0.);float w=0.;for(int i=-6;i<=6;i++){float g=exp(-float(i*i)/14.);vec3 c=min(texture(t,uv+dir*float(i)).rgb,8.);float m=max(c.r,max(c.g,c.b));s+=c*max(m-cut,0.)/max(m,.001)*g;w+=g;}o=vec4(s/w,1.);}";
static const char *FS_FINAL = "#version 330\nin vec2 uv;out vec4 o;uniform sampler2D t,b;uniform float bright;\n"
 "void main(){vec3 c=texture(t,uv).rgb+texture(b,uv).rgb*.55;c*=bright;c=clamp((c*(2.51*c+.03))/(c*(2.43*c+.59)+.14),0.,1.);\n"
 "c=mix(vec3(dot(c,vec3(.3,.59,.11))),c,.86);vec2 e=uv-.5;c*=1.-dot(e,e)*.45;o=vec4(pow(max(c,0.),vec3(1./2.2)),1.);}";
static const char *VS_HUD = "#version 330\nlayout(location=0)in vec4 a;layout(location=1)in vec4 c;out vec2 uv;out vec4 col;uniform vec2 size;void main(){uv=a.zw;col=c;gl_Position=vec4(a.x/size.x*2.-1.,1.-a.y/size.y*2.,0.,1.);}";
static const char *FS_HUD = "#version 330\nin vec2 uv;in vec4 col;out vec4 o;uniform sampler2D t;void main(){o=col;if(uv.x>=0.)o.a*=texture(t,uv).r;}";

static GLuint shader(GLenum kind, const char *src) {
    GLuint s = glCreateShader(kind); GLint ok; char msg[2000];
    glShaderSource(s, 1, &src, 0); glCompileShader(s); glGetShaderiv(s, COMPILED, &ok);
    if (!ok) { glGetShaderInfoLog(s, sizeof msg, 0, msg); fprintf(stderr, "shader: %s\n", msg); return 0; }
    return s;
}
static GLuint program(const char *vs, const char *fs) {
    GLuint v = shader(VERT, vs), f = shader(FRAG, fs), p; GLint ok; char msg[2000];
    if (!v || !f) return 0;
    p = glCreateProgram(); glAttachShader(p, v); glAttachShader(p, f); glLinkProgram(p); glGetProgramiv(p, LINKED, &ok);
    if (!ok) { glGetProgramInfoLog(p, sizeof msg, 0, msg); fprintf(stderr, "link: %s\n", msg); return 0; }
    return p;
}
#define U(p, n) glGetUniformLocation(p, n)
static void u3(GLuint p, const char *n, const float *v) { glUniform3f(U(p, n), v[0], v[1], v[2]); }

static GLuint texture(int w, int h, GLint internal, GLenum format, GLenum type, GLint filter) {
    GLuint t; glGenTextures(1, &t); glBindTexture(GL_TEXTURE_2D, t);
    glTexImage2D(GL_TEXTURE_2D, 0, internal, w, h, 0, format, type, 0);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, CLAMP); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, CLAMP);
    return t;
}
static void attach(GLuint *fbo, GLuint tex) {
    if (!*fbo) glGenFramebuffers(1, fbo);
    glBindFramebuffer(FBO, *fbo); glFramebufferTexture2D(FBO, COLOR0, GL_TEXTURE_2D, tex, 0);
}
static int resize(int w, int h) {
    W = w; H = h;
    if (ms_fbo) { GLuint old[] = {hdr_tex, blur_tex[0], blur_tex[1], out_tex}; glDeleteTextures(4, old); }
    else { glGenFramebuffers(1, &ms_fbo); glGenRenderbuffers(1, &ms_col); glGenRenderbuffers(1, &ms_dep); }
    glBindRenderbuffer(RBO, ms_col); glRenderbufferStorageMultisample(RBO, 4, RGBA16F, w, h);
    glBindRenderbuffer(RBO, ms_dep); glRenderbufferStorageMultisample(RBO, 4, DEPTH24, w, h);
    glBindFramebuffer(FBO, ms_fbo); glFramebufferRenderbuffer(FBO, COLOR0, RBO, ms_col); glFramebufferRenderbuffer(FBO, DEPTH_AT, RBO, ms_dep);
    if (glCheckFramebufferStatus(FBO) != COMPLETE) return 0;
    hdr_tex = texture(w, h, RGBA16F, GL_RGBA, GL_FLOAT, GL_LINEAR); attach(&hdr_fbo, hdr_tex);
    for (int i = 0; i < 2; i++) { blur_tex[i] = texture(w / 4 + 1, h / 4 + 1, RGBA16F, GL_RGBA, GL_FLOAT, GL_LINEAR); attach(&blur_fbo[i], blur_tex[i]); }
    out_tex = texture(w, h, GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, GL_LINEAR); attach(&out_fbo, out_tex);
    return glCheckFramebufferStatus(FBO) == COMPLETE;
}

static void make_font(void) {
    BITMAPINFO bi = {0}; void *bits; HDC m = CreateCompatibleDC(0); int side = FONT_CELL * 10;
    bi.bmiHeader.biSize = sizeof bi.bmiHeader; bi.bmiHeader.biWidth = side; bi.bmiHeader.biHeight = -side; bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
    HBITMAP bmp = CreateDIBSection(m, &bi, DIB_RGB_COLORS, &bits, 0, 0);
    HFONT f = CreateFontA(-46, 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, ANSI_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, "Segoe UI");
    SelectObject(m, bmp); SelectObject(m, f); SetTextColor(m, RGB(255, 255, 255)); SetBkMode(m, TRANSPARENT);
    for (int i = 0; i < 95; i++) {
        char c = (char)(32 + i); SIZE s; GetTextExtentPoint32A(m, &c, 1, &s); glyph_w[i] = (float)s.cx;
        TextOutA(m, i % 10 * FONT_CELL + 4, i / 10 * FONT_CELL, &c, 1);
    }
    GdiFlush();
    static unsigned char a[FONT_CELL * 10 * FONT_CELL * 10];
    for (int i = 0; i < side * side; i++) a[i] = ((unsigned char *)bits)[i * 4];
    glGenTextures(1, &font_tex); glBindTexture(GL_TEXTURE_2D, font_tex); glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, 0x8229 /* R8 */, side, side, 0, GL_RED, GL_UNSIGNED_BYTE, a);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    DeleteObject(f); DeleteObject(bmp); DeleteDC(m);
}

static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM a, LPARAM b) {
    if (m == WM_CLOSE) { PostQuitMessage(0); return 0; }
    if (m == WM_SETCURSOR && LOWORD(b) == HTCLIENT && GetForegroundWindow() == w) { SetCursor(0); return 1; }
    return DefWindowProcA(w, m, a, b);
}

// Returns 0 when ready, or the step that failed.
int32_t gfx_open(int32_t width, int32_t height, int32_t hide) {
    hidden = hide; SetProcessDPIAware();
    WNDCLASSA wc = {0}; wc.style = CS_OWNDC; wc.lpfnWndProc = proc; wc.hInstance = GetModuleHandleA(0); wc.lpszClassName = "BloodWorld"; wc.hCursor = LoadCursorA(0, (LPCSTR)IDC_ARROW);
    RegisterClassA(&wc);
    int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
    if (width <= 0) { width = sw * 4 / 5; height = sh * 4 / 5; }
    RECT r = {0, 0, width, height}; AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, 0);
    win = CreateWindowA("BloodWorld", "Endless World", WS_OVERLAPPEDWINDOW, (sw - (r.right - r.left)) / 2, (sh - (r.bottom - r.top)) / 2, r.right - r.left, r.bottom - r.top, 0, 0, wc.hInstance, 0);
    if (!win) return 1;
    dc = GetDC(win);
    PIXELFORMATDESCRIPTOR pf = {sizeof pf, 1, PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER, PFD_TYPE_RGBA, 32};
    if (!SetPixelFormat(dc, ChoosePixelFormat(dc, &pf), &pf)) return 2;
    HGLRC old = wglCreateContext(dc); if (!old || !wglMakeCurrent(dc, old)) return 3;
    typedef HGLRC(WINAPI * Make)(HDC, HGLRC, const int *); Make make = (Make)(void *)wglGetProcAddress("wglCreateContextAttribsARB");
    int want[] = {0x2091, 3, 0x2092, 3, 0x9126, 1, 0}; HGLRC ctx = make ? make(dc, 0, want) : 0;
    if (!ctx) return 4;
    wglMakeCurrent(dc, ctx); wglDeleteContext(old);
#define X(r, n, a) if (!(gl##n = (PFN_##n)(void *)wglGetProcAddress("gl" #n))) return 5;
    GL_FUNCS(X)
#undef X
    typedef BOOL(WINAPI * Swap)(int); Swap swap = (Swap)(void *)wglGetProcAddress("wglSwapIntervalEXT"); if (swap) swap(hide ? 0 : 1);
    p_world = program(VS_WORLD, FS_WORLD); p_shadow = program(VS_SHADOW, FS_SHADOW); p_sky = program(FULL, FS_SKY);
    p_blur = program(FULL, FS_BLUR); p_final = program(FULL, FS_FINAL); p_hud = program(VS_HUD, FS_HUD);
    if (!p_world || !p_shadow || !p_sky || !p_blur || !p_final || !p_hud) return 6;
    glGenVertexArrays(1, &empty_vao); glGenVertexArrays(1, &hud_vao); glBindVertexArray(hud_vao); glGenBuffers(1, &hud_vbo); glBindBuffer(ARRAY, hud_vbo);
    glEnableVertexAttribArray(0); glVertexAttribPointer(0, 4, GL_FLOAT, 0, 32, 0); glEnableVertexAttribArray(1); glVertexAttribPointer(1, 4, GL_FLOAT, 0, 32, (void *)16);
    shadow_tex = texture(SHADOW, SHADOW, DEPTH24, GL_DEPTH_COMPONENT, GL_FLOAT, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, CMP_MODE, CMP_REF); glTexParameteri(GL_TEXTURE_2D, 0x884D, GL_LEQUAL);
    glGenFramebuffers(1, &shadow_fbo); glBindFramebuffer(FBO, shadow_fbo); glFramebufferTexture2D(FBO, DEPTH_AT, GL_TEXTURE_2D, shadow_tex, 0); glDrawBuffer(GL_NONE); glReadBuffer(GL_NONE);
    make_font();
    if (!resize(width, height)) return 7;
    // For testing: show the window without taking the keyboard or the mouse.
    if (getenv("GAME_BACKGROUND")) ShowWindow(win, SW_SHOWNOACTIVATE);
    else if (!hide) { ShowWindow(win, SW_SHOW); SetForegroundWindow(win); }
    return 0;
}

void gfx_poll(GfxInput *in) {
    static int was; MSG m;
    memset(in, 0, sizeof *in);
    while (PeekMessageA(&m, 0, 0, 0, PM_REMOVE)) { if (m.message == WM_QUIT) in->quit = 1; TranslateMessage(&m); DispatchMessageA(&m); }
    if (!hidden) {
        RECT r; GetClientRect(win, &r);
        if (r.right > 0 && r.bottom > 0 && (r.right != W || r.bottom != H)) resize(r.right, r.bottom);
        int now = GetForegroundWindow() == win;
#define DOWN(k) ((GetAsyncKeyState(k) & 0x8000) != 0)
        if (now) {
            POINT c = {r.right / 2, r.bottom / 2}, p; ClientToScreen(win, &c); GetCursorPos(&p);
            // The first frame after switching to the window must not spin the view.
            if (was) { in->turn = (float)(p.x - c.x); in->tilt = (float)(p.y - c.y); }
            SetCursorPos(c.x, c.y);
            in->forward = (DOWN('W') || DOWN(VK_UP)) - (DOWN('S') || DOWN(VK_DOWN)); in->side = (DOWN('D') || DOWN(VK_RIGHT)) - (DOWN('A') || DOWN(VK_LEFT));
            in->run = DOWN(VK_SHIFT); in->jump = DOWN(VK_SPACE); if (DOWN(VK_ESCAPE)) in->quit = 1;
        }
        was = now; in->focused = now;
    }
    in->width = W; in->height = H;
}

// Ten floats per vertex: position, normal, color, material (0 solid, 1 sways, 2 water, 3 glows, 4 mist).
void gfx_mesh(int32_t slot, const float *v, size_t n) {
    if (slot < 0 || slot >= MESHES) return;
    if (!mesh[slot].vao) {
        glGenVertexArrays(1, &mesh[slot].vao); glGenBuffers(1, &mesh[slot].vbo);
        glBindVertexArray(mesh[slot].vao); glBindBuffer(ARRAY, mesh[slot].vbo);
        int at[] = {0, 3, 6, 9}, size[] = {3, 3, 3, 1};
        for (int i = 0; i < 4; i++) { glEnableVertexAttribArray(i); glVertexAttribPointer(i, size[i], GL_FLOAT, 0, 40, (void *)(size_t)(at[i] * 4)); }
    }
    glBindBuffer(ARRAY, mesh[slot].vbo); glBufferData(ARRAY, (ptrdiff_t)(n * 4), v, STATIC); mesh[slot].count = (int)(n / 10);
}

void gfx_draw(int32_t slot, float x, float y, float z, float yaw, float scale) {
    if (slot < 0 || slot >= MESHES || ndraws >= DRAWS || !mesh[slot].count) return;
    draws[ndraws].slot = slot; draws[ndraws].x = x; draws[ndraws].y = y; draws[ndraws].z = z; draws[ndraws].yaw = yaw; draws[ndraws].scale = scale; ndraws++;
}

static void quad(float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1, const float *c) {
    if (nhud + 48 > (int)(sizeof hud / 4)) return;
    float p[6][4] = {{x0, y0, u0, v0}, {x1, y0, u1, v0}, {x1, y1, u1, v1}, {x0, y0, u0, v0}, {x1, y1, u1, v1}, {x0, y1, u0, v1}};
    for (int i = 0; i < 6; i++) { memcpy(hud + nhud, p[i], 16); memcpy(hud + nhud + 4, c, 16); nhud += 8; }
}
void gfx_rect(float x, float y, float w, float h, float r, float g, float b, float a) {
    float c[] = {r, g, b, a}; quad(x, y, x + w, y + h, -1, -1, -1, -1, c);
}
// align: 0 left, 1 center, 2 right. size is the text height in pixels.
void gfx_text(const char *s, size_t n, float x, float y, float size, int32_t align, float r, float g, float b, float a) {
    float k = size / FONT_CELL, total = 0;
    for (size_t i = 0; i < n; i++) if (s[i] >= 32 && s[i] < 127) total += glyph_w[s[i] - 32] * k;
    x -= align == 1 ? total / 2 : align == 2 ? total : 0;
    float ink[] = {r, g, b, a}, dark[] = {0, 0, 0, a * .6f};
    for (int pass = 0; pass < 2; pass++) {
        float at = x + (pass ? 0 : size * .05f), top = y + (pass ? 0 : size * .05f);
        for (size_t i = 0; i < n; i++) {
            if (s[i] < 32 || s[i] >= 127) continue;
            int g_ = s[i] - 32; float u = (float)(g_ % 10) / 10, v = (float)(g_ / 10) / 10;
            quad(at - 4 * k, top, at + (FONT_CELL - 4) * k, top + size, u, v, u + .1f, v + .1f, pass ? ink : dark); at += glyph_w[g_] * k;
        }
    }
}

static void mul(float *o, const float *a, const float *b) { // o = a * b, column-major
    float t[16];
    for (int c = 0; c < 4; c++) for (int r = 0; r < 4; r++) { t[c * 4 + r] = 0; for (int k = 0; k < 4; k++) t[c * 4 + r] += a[k * 4 + r] * b[c * 4 + k]; }
    memcpy(o, t, sizeof t);
}
static void look(float *m, const float *r, const float *u, const float *f, const float *e) {
    float t[16] = {r[0], u[0], -f[0], 0, r[1], u[1], -f[1], 0, r[2], u[2], -f[2], 0, 0, 0, 0, 1};
    t[12] = -(r[0] * e[0] + r[1] * e[1] + r[2] * e[2]); t[13] = -(u[0] * e[0] + u[1] * e[1] + u[2] * e[2]); t[14] = f[0] * e[0] + f[1] * e[1] + f[2] * e[2];
    memcpy(m, t, sizeof t);
}
static void cross(float *o, const float *a, const float *b) { o[0] = a[1] * b[2] - a[2] * b[1]; o[1] = a[2] * b[0] - a[0] * b[2]; o[2] = a[0] * b[1] - a[1] * b[0]; }
static void norm(float *v) { float l = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); v[0] /= l; v[1] /= l; v[2] /= l; }
static void draw_all(GLuint p) {
    GLint place = U(p, "place"), rot = U(p, "rot");
    for (int i = 0; i < ndraws; i++) {
        glUniform4f(place, draws[i].x, draws[i].y, draws[i].z, draws[i].scale); glUniform2f(rot, cosf(draws[i].yaw), sinf(draws[i].yaw));
        glBindVertexArray(mesh[draws[i].slot].vao); glDrawArrays(GL_TRIANGLES, 0, mesh[draws[i].slot].count);
    }
}
static void sky_uniforms(GLuint p, const GfxView *v, const float *sd) {
    u3(p, "sky", v->sky); u3(p, "horizon", v->horizon); u3(p, "sun", v->sun); u3(p, "sundir", sd); glUniform1f(U(p, "time"), v->time);
}

// Draws everything queued since the last frame and shows it.
void gfx_present(const GfxView *v) {
    float f[3] = {cosf(v->yaw) * cosf(v->pitch), sinf(v->pitch), sinf(v->yaw) * cosf(v->pitch)}, r[3] = {-sinf(v->yaw), 0, cosf(v->yaw)}, u[3];
    cross(u, r, f);
    float sd[3] = {.38f, .55f, -.62f}; norm(sd);
    float th = tanf(v->fov / 2), asp = (float)W / (float)H, zn = .05f, zf = 400;
    float proj[16] = {1 / (th * asp), 0, 0, 0, 0, 1 / th, 0, 0, 0, 0, (zf + zn) / (zn - zf), -1, 0, 0, 2 * zf * zn / (zn - zf), 0}, view[16], vp[16];
    look(view, r, u, f, v->eye); mul(vp, proj, view);
    // The shadow box follows the player in whole texels, so shadow edges do not crawl.
    float half = 22, sf[3] = {-sd[0], -sd[1], -sd[2]}, sr[3], su[3], y[3] = {0, 1, 0}, sv[16], svp[16];
    cross(sr, sf, y); norm(sr); cross(su, sr, sf);
    float c[3] = {v->eye[0] + cosf(v->yaw) * 13, 0, v->eye[2] + sinf(v->yaw) * 13}, texel = 2 * half / SHADOW;
    float a = c[0] * sr[0] + c[2] * sr[2], b = c[0] * su[0] + c[2] * su[2]; a = floorf(a / texel) * texel - a; b = floorf(b / texel) * texel - b;
    for (int i = 0; i < 3; i++) c[i] += sr[i] * a + su[i] * b;
    float se[3] = {c[0] + sd[0] * 50, c[1] + sd[1] * 50, c[2] + sd[2] * 50}, orth[16] = {1 / half, 0, 0, 0, 0, 1 / half, 0, 0, 0, 0, -2 / 110.f, 0, 0, 0, -1, 1};
    look(sv, sr, su, sf, se); mul(svp, orth, sv);

    glEnable(GL_DEPTH_TEST); glDisable(GL_BLEND);
    glBindFramebuffer(FBO, shadow_fbo); glViewport(0, 0, SHADOW, SHADOW); glClear(GL_DEPTH_BUFFER_BIT); glEnable(GL_POLYGON_OFFSET_FILL); glPolygonOffset(1.5f, 2);
    glUseProgram(p_shadow); glUniformMatrix4fv(U(p_shadow, "svp"), 1, 0, svp); glUniform1f(U(p_shadow, "time"), v->time); draw_all(p_shadow); glDisable(GL_POLYGON_OFFSET_FILL);

    glBindFramebuffer(FBO, ms_fbo); glViewport(0, 0, W, H); glClear(GL_DEPTH_BUFFER_BIT); glDisable(GL_DEPTH_TEST);
    glUseProgram(p_sky); sky_uniforms(p_sky, v, sd); u3(p_sky, "fwd", f); u3(p_sky, "right", r); u3(p_sky, "up", u); glUniform2f(U(p_sky, "lens"), th * asp, th);
    glBindVertexArray(empty_vao); glDrawArrays(GL_TRIANGLES, 0, 3); glEnable(GL_DEPTH_TEST);
    glUseProgram(p_world); sky_uniforms(p_world, v, sd); u3(p_world, "eye", v->eye); u3(p_world, "light", v->light); glUniform1f(U(p_world, "fog"), v->fog);
    glUniformMatrix4fv(U(p_world, "vp"), 1, 0, vp); glUniformMatrix4fv(U(p_world, "svp"), 1, 0, svp);
    glActiveTexture(TEX0); glBindTexture(GL_TEXTURE_2D, shadow_tex); glUniform1i(U(p_world, "shadow"), 0); draw_all(p_world);

    glBindFramebuffer(FBO_READ, ms_fbo); glBindFramebuffer(FBO_DRAW, hdr_fbo); glBlitFramebuffer(0, 0, W, H, 0, 0, W, H, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glDisable(GL_DEPTH_TEST); glBindVertexArray(empty_vao); glUseProgram(p_blur); glViewport(0, 0, W / 4 + 1, H / 4 + 1);
    for (int i = 0; i < 4; i++) {
        glBindFramebuffer(FBO, blur_fbo[i & 1]); glBindTexture(GL_TEXTURE_2D, i ? blur_tex[!(i & 1)] : hdr_tex); glUniform1f(U(p_blur, "cut"), i ? 0 : 1.1f);
        glUniform2f(U(p_blur, "dir"), i & 1 ? 0 : 4.f * (i ? 1.6f : 1) / W, i & 1 ? 4.f * (i > 1 ? 1.6f : 1) / H : 0); glDrawArrays(GL_TRIANGLES, 0, 3);
    }
    glBindFramebuffer(FBO, out_fbo); glViewport(0, 0, W, H); glUseProgram(p_final); glBindTexture(GL_TEXTURE_2D, hdr_tex); glUniform1i(U(p_final, "t"), 0);
    // Eyes adapt: dark places are shown brighter than they are.
    float lum = 0; for (int i = 0; i < 3; i++) lum += v->sky[i] * .15f + v->horizon[i] * .15f + v->light[i] * .2f;
    float bright = .6f / (lum + .08f); glUniform1f(U(p_final, "bright"), bright < .92f ? .92f : bright > 2.6f ? 2.6f : bright);
    glActiveTexture(TEX0 + 1); glBindTexture(GL_TEXTURE_2D, blur_tex[1]); glUniform1i(U(p_final, "b"), 1); glActiveTexture(TEX0); glDrawArrays(GL_TRIANGLES, 0, 3);
    if (nhud) {
        glEnable(GL_BLEND); glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA); glUseProgram(p_hud); glUniform2f(U(p_hud, "size"), (float)W, (float)H);
        glBindTexture(GL_TEXTURE_2D, font_tex); glUniform1i(U(p_hud, "t"), 0); glBindVertexArray(hud_vao); glBindBuffer(ARRAY, hud_vbo); glBufferData(ARRAY, nhud * 4, hud, STREAM);
        glDrawArrays(GL_TRIANGLES, 0, nhud / 8); glDisable(GL_BLEND);
    }
    if (!hidden) { glBindFramebuffer(FBO_READ, out_fbo); glBindFramebuffer(FBO_DRAW, 0); glBlitFramebuffer(0, 0, W, H, 0, 0, W, H, GL_COLOR_BUFFER_BIT, GL_NEAREST); SwapBuffers(dc); }
    else glFinish();
    ndraws = nhud = 0;
}

// Saves the last frame as a BMP. Returns 1 on success.
int32_t gfx_save(const char *path) {
    int row = (W * 3 + 3) & ~3; DWORD size = (DWORD)(row * H); unsigned char *px = HeapAlloc(GetProcessHeap(), 0, size); FILE *f = fopen(path, "wb");
    if (!px || !f) return 0;
    glBindFramebuffer(FBO, out_fbo); glPixelStorei(GL_PACK_ALIGNMENT, 4); glReadPixels(0, 0, W, H, 0x80E0 /* BGR */, GL_UNSIGNED_BYTE, px);
    BITMAPFILEHEADER fh = {0x4D42, 54 + size, 0, 0, 54}; BITMAPINFOHEADER ih = {40, W, H, 1, 24, 0, size};
    fwrite(&fh, 14, 1, f); fwrite(&ih, 40, 1, f); fwrite(px, size, 1, f); fclose(f); HeapFree(GetProcessHeap(), 0, px);
    return glGetError() == 0;
}
void gfx_close(void) { if (win) DestroyWindow(win); }
