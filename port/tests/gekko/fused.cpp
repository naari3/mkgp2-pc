/*
 * Where MWCC fuses a multiplication with an addition: small functions of the
 * port's own, with the number of fused instructions MWCC GC/2.6 makes of each
 * (flags of the game's units, counted 2026-12-30). port/tools/mwcc_fmadd.py
 * run by itself compiles this file with clang and compares its own choice.
 */

namespace a_ {
struct V { float x,y,z; };
static inline float Id(float x){ if (x > 0.0f) return x*0.3f; return x; }
/* 1 */ float t1(float a,float b){ return a*a+b*b; }
/* 1 */ float t2(float a,float b,float c,float d){ return a*b+c*d; }
/* 0 */ float t3(const V*v){ return v->x*v->x+v->z*v->z; }
/* 0 */ float t4(const V*v){ return Id(v->x*v->x+v->z*v->z); }
/* 0 */ float t5(const V*v){ return Id(v->x*v->x+v->y*v->y+v->z*v->z); }
/* 0 */ float t6(const V*v){ float s = v->x*v->x+v->z*v->z; return s > 1.0f ? s : 0.0f; }
/* 2 */ float t7(const V*v,const V*w){ return v->x*w->x+v->y*w->y+v->z*w->z; }
/* 1 */ float t8(float a,float b,float c){ return a-b*c; }
/* 1 */ float t9(float a,float b,float c,float d){ return a*b-c*d; }
/* 2 */ void t10(V*o,float a,float b,float c,float d){ o->x = a*b+c*d; o->y=a+b*c; }
/* 0 */ float t11(const V*v){ float s; s = v->x*v->x+v->z*v->z; if (s > 0.0f) return s*0.3f; return s; }
float g(float);
/* 0 */ float t12(const V*v){ return g(v->x*v->x+v->z*v->z); }
}

namespace b_ {
struct V { float x,y,z; };
/* 1 */ float u1(const V*v,const V*w){ return v->x*v->x+v->y*w->y; }
/* 1 */ float u2(const V*v,const V*w){ return v->x*w->x+v->z*v->z; }
/* 0 */ float u3(const V*v,float k){ return v->x*v->x+k; }
/* 0 */ float u4(const V*v,float k){ return k-v->x*v->x; }
/* 2 */ float u5(const V*v,float k){ float a=v->x*k+v->y; float b=v->x*3.0f+v->z; return a*b; }
/* 1 */ float u6(const V*v,const V*w){ return v->x*w->x+v->x*w->y; }
/* 1 */ float u7(const V*v){ float x=v->x, z=v->z; return x*x+z*z; }
void h(V*);
/* 0 */ float u8(){ V d; h(&d); return d.x*d.x+d.z*d.z; }
/* 1 */ float u9(const V*a,const V*b){ V d; d.x=a->x-b->x; d.y=a->y-b->y; d.z=a->z-b->z; return d.x*d.x+d.z*d.z; }
/* 1 */ float u10(const V*a,const V*b){ float dx=a->x-b->x, dz=a->z-b->z; return dx*dx+dz*dz; }
/* 0 */ float u11(const V*a,const V*b){ return (a->x-b->x)*(a->x-b->x)+(a->z-b->z)*(a->z-b->z); }
/* 1 */ float u12(const V*v,const V*w,float t){ return v->x*(1.0f-t)+w->x*t; }
/* 1 */ float u13(const V*v,float k){ return v->x*k+v->x*k*k; }
extern float G;
/* 0 */ float u14(float a){ return G*G+a; }
/* 1 */ float u15(float a){ return G*a+G; }
/* 1 */ float u16(const V*v,float k){ return v->x*k+v->x; }
/* 1 */ void u17(V*v,float k){ v->x += v->x*k; }
/* 2 */ void u18(V*v,float k){ v->x = v->x*k+v->x*v->y; v->y=v->x*k+v->z; }
}

namespace d_ {
struct V { float x,y,z; float Dot(const V&o) const { return x*o.x+y*o.y+z*o.z; } float Sq() const { return x*x+y*y+z*z; } };
static inline float Sq(float a){ return a*a; }
static inline float SqR(const float&a){ return a*a; }
static inline float Mul(float a,float b){ return a*b; }
static inline float Lerp(float a,float b,float t){ return a+(b-a)*t; }
/* 0 */ float w1(const V*v){ return Sq(v->x)+Sq(v->z); }
/* 0 */ float w2(float a,float b){ return Sq(a)+Sq(b); }
/* 0 */ float w3(float a,float b,float c){ return Mul(a,b)+c; }
/* 0 */ float w4(const V*v,const V*u,float c){ return Mul(v->x,u->x)+c; }
/* 0 */ float w5(const V*v,const V*u,float c){ return Mul(v->x*c,u->x)+c; }
/* 1 */ float w6(const V*v){ V d=*v; return d.x*d.x+d.z*d.z; }
/* 0 */ float w7(const V*v){ return SqR(v->x)+SqR(v->z); }
void h(V*);
static inline void Sub(V*o,const V*a,const V*b){ o->x=a->x-b->x; o->y=a->y-b->y; o->z=a->z-b->z; }
/* 1 */ float w8(const V*a,const V*b){ V d; Sub(&d,a,b); return d.x*d.x+d.z*d.z; }
/* 2 */ float w9(const V*a,const V*b){ V d; Sub(&d,a,b); return d.Sq(); }
/* 0 */ float w11(float a,float b,float c){ float t=a*b; return t+c; }
/* 0 */ float w12(float*p,float c){ float t=p[0]*p[1]; return c-t; }
/* 3 */ float w13(const V*a,const V*b,float t){ return a->x*Lerp(a->y,b->y,t)+Lerp(a->z,b->z,t); }
/* 0 */ float w14(float *p,int i,float c){ return p[i]*p[i]+c; }
/* 1 */ float w15(float *p,int i,float c){ return -(p[i]*p[1]+c); }
/* 1 */ float w16(float *p,int i,float c){ return c+p[i]*-p[1]; }
/* 2 */ float w17(float *p,float c){ return (p[0]*p[1])+(c+p[2]*p[3]); }
/* 1 */ double w18(double *p,double c){ return p[0]*p[1]+c; }
/* 1 */ float w19(double *p,float c){ return p[0]*c+p[1]; }
/* 1 */ float w20(float *p,float a,float b){ return a*b*p[1]+p[0]*p[2]*p[3]; }
/* 1 */ float w21(float *p,float a){ return p[0]*2.0f+a; }
/* 1 */ float w22(float *p,int a){ return p[0]*2.0f+(float)a; }
/* 2 */ void w23(float *p,float a){ p[0]+=a*p[1]; p[1]-=p[2]*a; p[2]*=a; }
}

namespace e_ {
struct V { float x,y,z; };
void g(float); extern float G;
/* 1 */ float x1(const V*v,const V*w,float c,float k){ float t=v->x+k; return t*(v->x*w->x+c); }
/* 1 */ float x2(const V*v,const V*w,float c,float k){ float t=v->x+k; g(t); return v->x*w->x+c; }
/* 1 */ float x3(const V*v,const V*w,float c,float k){ float r=v->x*w->x+c; return r*(v->x+k); }
/* 1 */ float x4(const V*v,const V*w,float c,float k){ return v->x*w->x+v->x*w->y; }
/* 2 */ float x5(const V*v,const V*w,float c,float k){ float r=v->x*w->x+c; float s=v->x*w->y+k; return r/s; }
/* 2 */ float x6(float*o,float a,float b,float c,float k){ float r=(a-b)*c+k; float s=(a-b)*k+c; return r/s; }
/* 0 */ float x7(const V*v,const V*w,float c,float k){ float dx=v->x-w->x; float dy=v->y-w->y; return dx*w->x+dy*w->y; }
/* 0 */ float x8(const V*v,const V*w,float c,float k){ float dx=v->x; return dx*v->x+c; }
/* 1 */ float x9(const V*v,const V*w,float c,float k){ if(v->x>k) c=v->x*w->x+c; return c; }
/* 1 */ float y1(const V*v,const V*w,float c,float k){ if(w->x>k) return v->x*k+w->x*c; return c; }
/* 3 */ void y2(V*v,const V*w,float c){ v->x=v->x*c+w->x; v->y=v->y*c+w->y; v->z=v->z*c+w->z; }
/* 2 */ void y3(V*v,const V*w,float c){ v->x+=w->x*c; v->y+=w->x*c; }
/* 2 */ void y4(V*v,const V*w,float c){ v->x+=w->x*c; v->y+=w->x*c*c; v->z=w->x*c; }
/* 0 */ float y5(float a,float b,float c){ return a*b+c+a*b; }
/* 0 */ float y6(float a,float b,float c,float*p){ *p=a*b; return a*b+c; }
}

namespace f_ {
struct V { float x,y,z; };
extern float G; float N(float); extern const float K;
inline float TurnBy(float a,float d){ return N(a+d*G); }
inline void TurnR(float&a,float d){ a+=d*G; }
inline void TurnR2(float&a,float d){ a=N(a+d*G); }
inline void TurnR3(float&a,float d){ a=a+d*2.0f; if(a>1.0f) a-=1.0f; }
inline float Lp(const float&a,const float&b,float t){ return a+(b-a)*t; }
/* 1 */ void z1(V*v,float d){ TurnR(v->x,d); }
/* 1 */ void z3(V*v,float d){ TurnR2(v->x,d); }
/* 1 */ void z4(V*v,float d){ v->x=TurnBy(v->x,d); }
/* 1 */ void z5(V*v,V*w){ TurnR3(v->x,w->x); }
/* 0 */ void z6(V*v,V*w){ TurnR3(v->x,3.0f); }
/* 1 */ float z7(V*v,V*w,float t){ return Lp(v->x,w->x,t); }
/* 1 */ float z8(V*v,V*w,float t){ return v->x+(w->x-v->x)*t; }
/* 0 */ float z9(V*v,V*w,float t){ return v->x+3.0f*2.0f; }
}

namespace g_ {
struct V { float x,y,z; V(float a,float b,float c):x(a),y(b),z(c){} V(){} void Sub(const V&o){ x-=o.x; y-=o.y; z-=o.z; } void Set(float a,float b,float c){x=a;y=b;z=c;} };
struct P { float x,y,z; };
inline V operator-(const V&a,const V&b){ return V(a.x-b.x,a.y-b.y,a.z-b.z); }
inline void PSub(P*o,const P*a,const P*b){ o->x=a->x-b->x; o->y=a->y-b->y; o->z=a->z-b->z; }
/* 2 */ float a1(float*p,const V*q){ V d(p[0],p[1],p[2]); d.Sub(*q); return d.x*d.x+d.y*d.y+d.z*d.z; }
/* 2 */ float a2(const V*p,const V*q){ V d=*p-*q; return d.x*d.x+d.y*d.y+d.z*d.z; }
/* 1 */ float a3(const V*p,const V*q,float k){ V d=*p-*q; return d.x*k+d.y; }
/* 2 */ float a4(const P*p,const P*q){ P d; PSub(&d,p,q); return d.x*d.x+d.y*d.y+d.z*d.z; }
/* 2 */ float a5(const P*p,const P*q){ P d; d.x=p->x-q->x; d.y=p->y-q->y; d.z=p->z-q->z; return d.x*d.x+d.y*d.y+d.z*d.z; }
/* 0 */ float a6(float a,float b,float c,float d){ float x1=a*b-c*d; float x2=a*b+c*d; return x1/x2; }
/* 1 */ float a7(float a,float b,float c,float d){ float x1=a*b-c*d; float x2=a*b+c; return x1/x2; }
/* 2 */ void a8(float a,float b,float c,float d,float*o){ o[0]=a*c-b*d; o[1]=a*d+b*c; if(a>b) o[2]=a*c+b; }
/* 2 */ void a9(float a,float b,float c,float d,float*o){ o[0]=a*c-b; o[1]=c*a+b; }
/* 2 */ float b1(float*p,const V*q){ V d(p[0],p[1],p[2]); return d.x*d.x+d.y*d.y+d.z*d.z; }
/* 1 */ float b2(const V*q,float a,float b){ V d(a,b,a); d.Sub(*q); return d.x*d.x+d.y*d.y; }
/* 1 */ float b3(const V*q){ V d; d.Set(q->x,q->y,q->z); return d.x*d.x+d.y*d.y; }
void c1(P*q); 
/* 0 */ float b4(){ P d; c1(&d); return d.x*d.x+d.y*d.y; }
/* 1 */ float b5(){ P d; c1(&d); return d.x*d.y+d.y*d.z; }
}

namespace h_ {
struct V { float x,y,z; float Sq() const { return x*x+y*y+z*z; } float D(const V&o) const { return x*o.x+y*o.y; } };
inline float Mag(const V*v){ return v->x*v->x+v->z*v->z; }
inline float Mag2(const V*v){ return Mag(v); }
inline float SqA(float a){ return a*a; }
void c1(V*);
/* 0 */ float a1(const V*v){ return v->Sq(); }
/* 1 */ float a3(const V*v){ V d=*v; return Mag(&d); }
/* 0 */ float a4(const V*v){ V d; c1(&d); return Mag(&d); }
/* 0 */ float a6(const V*v){ return Mag2(v); }
/* 1 */ float a7(const V*v){ V d; c1(&d); return d.D(*v); }
/* 1 */ float a9(const V*v,float k){ float dx=v->x-k; float dz=v->z-k; return dx*dx+dz*dz; }
/* 1 */ float b1(const V*v,float k){ float dx=v->x; float dz=v->z; if(k>0) dx=0; return dx*dx+dz*dz; }
/* 1 */ float b2(const V*v,float k){ float dx=v->x; float dz=v->z; if(k>dx) return dz; return dx*dx+dz*dz; }
/* 1 */ float b3(const V*v,float k){ return SqA(v->x)+k*v->z; }
}

namespace j_ {
struct V{float x,y,z,w;};
/* 1 */ float t2(float a,float b,float c,float d){ return a*b+c*d; }
/* 2 */ float t3(float a,float b,float c,float d,float e,float f){ return a*b+c*d+e*f; }
/* 3 */ float t4(float a,float b,float c,float d,float e,float f,float g,float h){ return a*b+c*d+e*f+g*h; }
/* 1 */ float m2(const V*a,const V*b){ return a->x*b->x+a->y*b->y; }
/* 2 */ float m3(const V*a,const V*b){ return a->x*b->x+a->y*b->y+a->z*b->z; }
/* 3 */ float m4(const V*a,const V*b){ return a->x*b->x+a->y*b->y+a->z*b->z+a->w*b->w; }
/* 1 */ float s2(float a,float b,float c,float d){ return a*b-c*d; }
/* 1 */ float s3(const V*a,const V*b){ return a->x*b->y-a->y*b->x; }
/* 2 */ float s4(const V*a,const V*b){ return a->x*b->y+a->y*b->x-a->z*b->z; }
/* 2 */ float s5(const V*a,const V*b){ return a->x*b->y-a->y*b->x+a->z*b->z; }
/* 1 */ float p1(const V*a,const V*b,float k){ return a->x*b->x+a->y*b->y+k; }
/* 2 */ float p2(const V*a,const V*b,float k){ return a->x*b->x+(a->y*b->y+k); }
/* 1 */ float p3(const V*a,const V*b,float k){ return (a->x+k)*b->x+(a->y-k)*b->y; }
/* 1 */ float p4(const V*a,const V*b,float k){ return a->x*k+b->x*(1.0f-k); }
}

namespace k_ {
/* 1 */ float a5(int c,float l0,float l1,float r[4][4]){ return l0*r[0][c]+l1*r[1][c]; }
/* 1 */ float a6(int c,float l0,float l1,float r[4][4]){ return l0*r[1][c]+l1*r[0][c]; }
/* 1 */ float a7(int c,float l0,float l1,float r[4][4]){ return l0*r[1][c]+l1*r[2][c]; }
/* 1 */ float a8(int c,float l0,float l1,float r[4][4]){ return l0*r[0][c]-l1*r[1][c]; }
/* 1 */ float a9(int c,float *l0,float*l1,float r[4][4]){ return *l0*r[0][c]+*l1*r[1][c]; }
/* 1 */ float b1(int c,float *l0,float*l1,float r[4]){ return *l0*r[c]+*l1; }
/* 0 */ float b2(int c,int d,float *l,float r[4]){ return l[c]*r[c]+l[d]*r[d]; }
/* 1 */ float b3(int c,int d,float *l,float r[4]){ return l[0]*r[0]+l[d]*r[d]; }
/* 1 */ float b4(int c,int d,float *l,float r[4]){ return l[c]*r[c]+l[1]*r[1]; }
/* 1 */ float b5(float a,float b,float *l,float r[4]){ return a*b+l[1]*r[1]; }
/* 1 */ float b6(float a,float b,float *l,float r[4]){ return l[1]*r[1]+a*b; }
/* 1 */ float b7(float a,float b,float *l,float r[4]){ return (l[1]-a)*r[1]+a*b; }
/* 1 */ float b8(float a,float b,float *l,float r[4]){ return a*b+(l[1]-a)*r[1]; }
}

namespace l_ {
/* 1 */ float a1(int i,int c,float l[4][4],float r[4][4]){ return l[i][0]*r[0][c]+l[i][1]*r[1][c]; }
/* 2 */ float a2(int i,int c,float l[4][4],float r[4][4]){ return l[i][0]*r[0][c]+l[i][1]*r[1][c]+l[i][2]*r[2][c]; }
/* 1 */ float a3(int i,int c,float l[4][4],float r[4][4]){ return l[i][1]*r[1][c]+l[i][2]*r[2][c]; }
/* 1 */ float a4(int i,int c,float l[4][4],float r[4][4]){ return l[0][i]*r[0][c]+l[1][i]*r[1][c]; }
/* 1 */ float a5(int i,int c,float l[4][4],float r[4][4]){ return l[i][0]*r[c][0]+l[i][1]*r[c][1]; }
/* 1 */ float a6(int i,int c,float l[4][4],float r[4][4]){ return l[i][0]*r[i][0]+l[i][1]*r[i][1]; }
/* 1 */ float a7(int i,int c,float l[4][4],float r[4][4]){ return l[i][1]*r[i][1]+l[i][2]*r[i][2]; }
struct V{float x,y,z;};
/* 1 */ float b8(int i,V*l,V*r){ return l[i].x*r->x+l[i].y*r->y; }
/* 1 */ float b9(int i,V*l,V*r){ return l[i].x*r[i].x+l[i].y*r[i].y; }
}

namespace m_ {
struct V{float x,y,z;}; struct W{float p[4]; V v[4]; float q[4];};
/* 0 */ float a1(int c,float *l,float *r){ return l[c]*r[c]+1.0f; }
/* 0 */ float a2(int c,float *l,float *r,float k){ return l[c]*r[c]+k; }
/* 0 */ float a5(int c,W*w,float k){ return w->p[c]*w->q[c]+k; }
/* 0 */ float a6(int c,W*w,float k){ return w->v[c].x*w->v[c].y+k; }
/* 1 */ float a7(int c,W*w,float k){ return w->v[c].x*w->q[c]+k; }
/* 0 */ float a8(int c,float *l,float *r,float k){ return l[c+1]*r[c+1]+k; }
/* 0 */ float a9(int c,float *l,float *r,float k){ return l[c]*r[c+1]+k; }
extern float G[4],H[4]; extern V U[4],T[4];
/* 0 */ float b1(int c,float k){ return G[c]*H[c]+k; }
/* 0 */ float b2(int c,float k){ return U[c].x*T[c].x+k; }
/* 0 */ float b3(int c,V*u,V*t,float k){ return u[c].x*t[c].x+k; }
/* 0 */ float b4(int c,V*u,V*t,float k){ return u[c].y*t[c].y+k; }
/* 0 */ float b5(int c,float*u,float k){ return (u[c]-k)*(1.0f-u[c])+k; }
/* 0 */ float b6(int c,int*u,float*l,float k){ return (float)u[c]*l[c]+k; }
/* 0 */ float b7(V*a,float k){ return a->x*(a->x-k)+k; }
}

namespace n_ {
struct V{float x,y,z;};
/* 1 */ float a1(const V*v,float c){ if(v->x>c) return 1; return v->x*v->x+c; }
/* 1 */ float a2(const V*v,float c){ float t=v->x+c; return t*(v->x*v->x+c); }
/* 1 */ float a3(const V*v,float c){ return (v->x*v->x+c)*v->x; }
/* 1 */ float a4(int c,float*l,float*r,float k){ if(l[c]>k) return 1; return l[c]*r[c]+k; }
/* 1 */ float a5(int c,float*l,float*r,float k,float*q){ q[c]=1; return l[c]*r[c]+k; }
/* 0 */ float a6(const V*v,const V*w,float c){ return (v->x-w->x)*(v->x-w->x)+c; }
/* 0 */ float a7(const V*v,const V*w,float c){ return (v->x-w->x)*(v->y-w->x)+c; }
/* 0 */ float a8(const V*v,const V*w,float c){ return (v->x-w->x)*(v->y/w->x)+c; }
/* 1 */ float a9(const V*v,const V*w,float c){ if(w->x>c) return 1; return (v->x-w->x)*(v->y/w->x)+c; }
/* 0 */ float b1(float a,float b,float c){ return (a-b)*(a-b)+c; }
/* 0 */ float b2(float a,float b,float c){ return (a-b)*(c+(a-b))+c; }
/* 1 */ float b3(float a,float b,float c){ float d=a-b; return d*d+c; }
/* 1 */ float b4(float a,float b,float c,float*o){ *o=a-b; return (a-b)*(a-b)+c; }
/* 1 */ float b5(const V*v,float c){ return v->x*v->x+v->y*v->x+c; }
/* 1 */ float b6(const V*v,float c){ return v->x*v->x+v->x*v->y+c; }
/* 1 */ float b7(const V*v,const V*w,float c){ return v->x*w->x+(v->x-c)*w->x; }
/* 0 */ float b8(int i,int j,float*l,float*r,float c){ return l[i*j]*r[i*j]+c; }
/* 0 */ float b9(V*const*p,float c){ return p[0]->x*p[0]->y+c; }
/* 1 */ float c1(V*const*p,float c){ if(p[0]==0) return 0; return p[0]->x*p[0]->y+c; }
/* 0 */ float c2(V*const*p,float c){ return p[0]->x*p[0]->x+c; }
/* 0 */ void c3(V*v,float c){ v->x=v->x*v->x+c; }
}

namespace o_ {
struct V{float x,y,z;}; struct Q{V*a;V*b;float k;}; extern V gV; extern float g1; extern Q gQ; extern V*gP;
/* 1 */ float a1(const V*v,float c){ return v->x*(v->x*v->x+c); }
/* 1 */ float a2(const V*v,float c){ return (v->x*v->x+c)-v->x; }
/* 1 */ float a3(const V*v,float c){ return v->x-(v->x*v->x+c); }
/* 1 */ float a4(const V*v,const V*w,float c){ return v->y*w->y+v->x*v->x; }
/* 1 */ float a5(const V*v,float c){ return v->x*v->y+v->x*v->x; }
/* 1 */ float a6(const V*v,float c){ return v->x*v->x-v->x*c; }
/* 1 */ float a7(float c){ return gV.x*gV.y+c; }
/* 1 */ float a8(Q*q,float c){ return q->a->x*q->b->x+q->k; }
/* 0 */ float a9(Q*q,float c){ return q->a->x*q->a->y+q->k; }
/* 0 */ float b1(float c){ return gP->x*gP->y+c; }
/* 1 */ float b2(float c){ return gQ.a->x*gQ.k+c; }
/* 1 */ float b3(int i,float c){ return (float)i*(float)i+c; }
/* 0 */ float b4(int i,int*p,float c){ return (float)p[0]*(float)p[0]+c; }
/* 0 */ float b5(Q*q,float c){ float t=q->a->x; float u=q->a->y; return t*u+c; }
/* 1 */ float b6(Q*q,float c){ float t=q->a->x; float u=q->a->y; if(c>0) c=1; return t*u+c; }
/* 1 */ float b7(Q*q,float c){ V*p=q->a; return p->x*p->y+c; }
/* 0 */ float b8(int i,Q*q,float c){ return q[i].a->x*q[i].k+c; }
/* 0 */ float b9(int n,V**q,float c){ for(int i=0;i<n;i++) c+=q[i]->x*q[i]->y; return c; }
/* 0 */ void c1(V*v,float c){ v->y=2.0f; v->x=v->x*v->x+c; }
/* 0 */ float c2(const V*v,float c){ float a=v->x*v->x+c; float b=v->x*v->x-v->y; return a/b; }
/* 2 */ float c3(const V*v,float c){ float a=v->x*v->y+c; float b=v->x*v->x-c; return a/b; }
float h(float); 
/* 0 */ float c4(const V*v,float c){ float a=v->x+c; h(a); return v->x*v->x-c; }
/* 1 */ float c5(float a,float b,float c){ return (1.0f-a)*b+(1.0f-a)*c; }
/* 1 */ float c6(float a,float b,float c){ return (1.0f-a)*(1.0f-a)*b+c; }
/* 0 */ float c7(float a,float b,float c){ return (1.0f-a)*((1.0f-a)*b)+c; }
/* 1 */ float c8(float t,const V*a,const V*b){ return t*t*a->x+t*b->x; }
}

namespace i_ {
struct P { float x,y; };
float R();
/* 0 */ void l1(P*p,int n,float d){ for(int i=0;i<n;i++) p[i].x=R()+1.5f*d; }
/* 0 */ void l2(P*p,int n,float d,float e){ for(int i=0;i<n;i++) p[i].x=p[i].y+e*d; }
/* 1 */ void l4(P*p,int n,const P*q){ for(int i=0;i<n;i++) p[i].x=R()+q->x*2.0f; }
/* 0 */ void l6(P*p,int n,float d){ float e=d+1.0f; for(int i=0;i<n;i++){ if(p[i].y>0) p[i].x=p[i].y+e*d; } }
/* 0 */ void l7(P*p,int n,float d){ int i=0; do { p[i].x=p[i].y+3.0f*d; } while(++i<n); }
/* 0 */ void l8(P*p,int n,float d){ for(int i=0;i<4;i++) p[i].x=p[i].y+3.0f*d; }
/* 0 */ void l9(P*p,int n,float d){ while(R()>0){ p->x=d*2.0f+p->y; p++; } }
}

/* Of two products in a sum: which one is fused, the left one (0.7f) or the right one (0.8f). */
namespace side_ {
struct S { float p,q,h,w,v; S*r; float u[4]; };
extern float T[4][3][4],U[4],P[4][4];
/* left */ float s1(S*s,float x,int c,int t,float y){ return 0.7f*(x) + 0.8f*x; }
/* left */ float s2(S*s,float x,int c,int t,float y){ return 0.7f*(x) + 0.8f*(9.0f*s->v); }
/* left */ float s3(S*s,float x,int c,int t,float y){ return 0.7f*(x) + 0.8f*(s->w-s->v); }
/* left */ float s4(S*s,float x,int c,int t,float y){ return 0.7f*(x) + 0.8f*P[t][c]; }
/* left */ float s5(S*s,float x,int c,int t,float y){ return 0.7f*(s->h) + 0.8f*x; }
/* left */ float s6(S*s,float x,int c,int t,float y){ return 0.7f*(s->h) + 0.8f*(9.0f*s->v); }
/* left */ float s7(S*s,float x,int c,int t,float y){ return 0.7f*(s->h) + 0.8f*(s->w-s->v); }
/* left */ float s8(S*s,float x,int c,int t,float y){ return 0.7f*(s->h) + 0.8f*P[t][c]; }
/* right */ float s9(S*s,float x,int c,int t,float y){ return 0.7f*(x*y) + 0.8f*x; }
/* right */ float s10(S*s,float x,int c,int t,float y){ return 0.7f*(x*y) + 0.8f*(9.0f*s->v); }
/* left */ float s11(S*s,float x,int c,int t,float y){ return 0.7f*(x*y) + 0.8f*(s->w-s->v); }
/* left */ float s12(S*s,float x,int c,int t,float y){ return 0.7f*(x*y) + 0.8f*P[t][c]; }
/* left */ float s13(S*s,float x,int c,int t,float y){ return 0.7f*(15.0f*s->p) + 0.8f*x; }
/* left */ float s14(S*s,float x,int c,int t,float y){ return 0.7f*(15.0f*s->p) + 0.8f*(9.0f*s->v); }
/* left */ float s15(S*s,float x,int c,int t,float y){ return 0.7f*(15.0f*s->p) + 0.8f*(s->w-s->v); }
/* left */ float s16(S*s,float x,int c,int t,float y){ return 0.7f*(15.0f*s->p) + 0.8f*P[t][c]; }
/* left */ float s17(S*s,float x,int c,int t,float y){ return 0.7f*((1.0f-x)) + 0.8f*x; }
/* left */ float s18(S*s,float x,int c,int t,float y){ return 0.7f*((1.0f-x)) + 0.8f*(9.0f*s->v); }
/* left */ float s19(S*s,float x,int c,int t,float y){ return 0.7f*((1.0f-x)) + 0.8f*(s->w-s->v); }
/* left */ float s20(S*s,float x,int c,int t,float y){ return 0.7f*((1.0f-x)) + 0.8f*P[t][c]; }
/* right */ float s21(S*s,float x,int c,int t,float y){ return 0.7f*((s->q+s->p)) + 0.8f*x; }
/* right */ float s22(S*s,float x,int c,int t,float y){ return 0.7f*((s->q+s->p)) + 0.8f*(9.0f*s->v); }
/* left */ float s23(S*s,float x,int c,int t,float y){ return 0.7f*((s->q+s->p)) + 0.8f*(s->w-s->v); }
/* left */ float s24(S*s,float x,int c,int t,float y){ return 0.7f*((s->q+s->p)) + 0.8f*P[t][c]; }
/* right */ float s25(S*s,float x,int c,int t,float y){ return 0.7f*(U[c]) + 0.8f*x; }
/* right */ float s26(S*s,float x,int c,int t,float y){ return 0.7f*(U[c]) + 0.8f*(9.0f*s->v); }
/* left */ float s27(S*s,float x,int c,int t,float y){ return 0.7f*(U[c]) + 0.8f*(s->w-s->v); }
/* left */ float s28(S*s,float x,int c,int t,float y){ return 0.7f*(U[c]) + 0.8f*P[t][c]; }
/* left */ float s29(S*s,float x,int c,int t,float y){ return 0.7f*(T[1][t][2]) + 0.8f*x; }
/* left */ float s30(S*s,float x,int c,int t,float y){ return 0.7f*(T[1][t][2]) + 0.8f*(9.0f*s->v); }
/* left */ float s31(S*s,float x,int c,int t,float y){ return 0.7f*(T[1][t][2]) + 0.8f*(s->w-s->v); }
/* left */ float s32(S*s,float x,int c,int t,float y){ return 0.7f*(T[1][t][2]) + 0.8f*P[t][c]; }
/* right */ float s33(S*s,float x,int c,int t,float y){ return 0.7f*(P[c][t]) + 0.8f*x; }
/* right */ float s34(S*s,float x,int c,int t,float y){ return 0.7f*(P[c][t]) + 0.8f*(9.0f*s->v); }
/* right */ float s35(S*s,float x,int c,int t,float y){ return 0.7f*(P[c][t]) + 0.8f*(s->w-s->v); }
/* left */ float s36(S*s,float x,int c,int t,float y){ return 0.7f*(P[c][t]) + 0.8f*P[t][c]; }
/* right */ float s37(S*s,float x,int c,int t,float y){ return 0.7f*(T[c][t][2]) + 0.8f*x; }
/* right */ float s38(S*s,float x,int c,int t,float y){ return 0.7f*(T[c][t][2]) + 0.8f*(9.0f*s->v); }
/* right */ float s39(S*s,float x,int c,int t,float y){ return 0.7f*(T[c][t][2]) + 0.8f*(s->w-s->v); }
/* left */ float s40(S*s,float x,int c,int t,float y){ return 0.7f*(T[c][t][2]) + 0.8f*P[t][c]; }
/* left */ float s41(S*s,float x,int c,int t,float y){ return 0.7f*(s->u[c]) + 0.8f*x; }
/* left */ float s42(S*s,float x,int c,int t,float y){ return 0.7f*(s->u[c]) + 0.8f*(9.0f*s->v); }
/* left */ float s43(S*s,float x,int c,int t,float y){ return 0.7f*(s->u[c]) + 0.8f*(s->w-s->v); }
/* left */ float s44(S*s,float x,int c,int t,float y){ return 0.7f*(s->u[c]) + 0.8f*P[t][c]; }
/* left */ float s45(S*s,float x,int c,int t,float y){ return 0.7f*((s->q+s->p)) - 0.8f*x; }
/* left */ float s46(S*s,float x,int c,int t,float y){ return 0.7f*((s->q+s->p)) - 0.8f*(9.0f*s->v); }
/* left */ float s47(S*s,float x,int c,int t,float y){ return 0.7f*((s->q+s->p)) - 0.8f*(s->w-s->v); }
/* left */ float s48(S*s,float x,int c,int t,float y){ return 0.7f*((s->q+s->p)) - 0.8f*P[t][c]; }
/* left */ float s49(S*s,float x,int c,int t,float y){ return 0.7f*(T[c][t][2]) - 0.8f*x; }
/* left */ float s50(S*s,float x,int c,int t,float y){ return 0.7f*(T[c][t][2]) - 0.8f*(9.0f*s->v); }
/* left */ float s51(S*s,float x,int c,int t,float y){ return 0.7f*(T[c][t][2]) - 0.8f*(s->w-s->v); }
/* left */ float s52(S*s,float x,int c,int t,float y){ return 0.7f*(T[c][t][2]) - 0.8f*P[t][c]; }
}

#ifndef __MWERKS__
#define __fabs __builtin_fabs
#endif

/* a product used again behind a branch */
namespace x_ {
struct V { float x,y,z; };
extern float G; float g(float);
/* 0 */ float c1(float a,float b,float c,float d){ float s=a*b+c; if (s==0.0f) return 0.0f; return a*b-d; }
/* 0 */ float c2(const V*a,const V*b,float c,float d){ float s=a->x*b->y+c; if (s==0.0f) return 0.0f; return a->x*b->y-d; }
/* 2 */ float c3(const V*a,const V*b,float c,float d){ float s=a->x*b->y+c; if (s==0.0f) { G=c; } return a->x*b->y-d; }
/* 2 */ float c4(const V*a,const V*b,float c,float d){ float s; if (c>0.0f) s=a->x*b->y+c; else s=c; return s*(a->x*b->y-d); }
/* 1 */ float c6(const V*a,const V*b,float c,float d){ float s=a->x*b->y+c; if (s==0.0f) return 0.0f; return d*c-a->x*b->y; }
/* 0 */ float c8(float a,float b,float c,float d){ float s=a*b+c; if (s==0.0f) g(s); return a*b-d; }
/* 1 */ float c9(float m[3][4]){ float t=m[0][0]*m[1][1]*m[2][2]+m[1][0]*m[0][1]*m[2][2]; if (t==0.0f) return 0.0f; return (m[0][0]*m[1][1]-m[1][0]*m[0][1])*t; }
/* 0 */ float c10(V*a,float c){ float s=a->x-3.0f*a->y; if (s<c) { a->x=c+3.0f*a->y; return 1.0f; } return 0.0f; }
/* 0 */ float c11(float a,float b,float c,float d){ float s=c-a*b; if (s==0.0f) return 0.0f; return a*b+d; }
/* 0 */ float c12(const V*a,const V*b,float c,float d){ float s=a->x*b->y+c; if (s==0.0f) return 0.0f; return d-a->x*b->y; }
/* 2 */ float c13(const V*a,const V*b,float c,float d){ float s=c-a->x*b->y; if (s==0.0f) return 0.0f; return d+-a->x*b->y; }
/* 2 */ float c14(const V*a,float c,float d){ float s=a->x*-3.0f+c; if (s==0.0f) return 0.0f; return a->x*3.0f+d; }
/* 0 */ float c15(const V*a,float c,float d){ float s=c-a->x*3.0f; if (s==0.0f) return 0.0f; return a->x*3.0f-d; }
/* 0 */ float c16(V*a,float c){ float s=a->x-0.7f*a->y; if (s<c) { a->x=c+0.7f*a->y; return 1.0f; } return 0.0f; }
}

/* calls in one of the two products of a sum */
namespace y_ {
struct V { float x,y,z; };
extern float G; float g(float);
extern const float T[64];
extern float P[4][4];
inline float Sq(float a){ return a*3.0f; }
inline float Ab(float a){ return a<0.0f?-a:a; }
struct H { int n; float s, s1, s2, u[4]; float R(){ if(++n>=64) n=0; return T[n]; } float R1(){ return s; } float R2(){ return s1*s2; } };
/* right */ float p1(H*h,V*v){ return 0.7f*h->R() + 0.8f*v->x; }
/* right */ float p2(H*h,V*v){ return 0.7f*h->R1() + 0.8f*v->x; }
/* right */ float p3(H*h,V*v){ return 0.7f*h->R1() + 0.8f*(v->x-v->y); }
/* left */ float p4(H*h,V*v){ return 0.7f*h->R1() + 0.8f*h->R(); }
/* left */ float p5(H*h,V*v){ return 0.7f*h->R() + 0.8f*h->R(); }
/* left */ float p6(H*h,V*v){ return 0.7f*h->R1() + 0.8f*h->R1(); }
/* right */ float p7(H*h,V*v,int i,int j){ return 0.7f*h->R1() + 0.8f*P[i][j]; }
/* left */ float p8(H*h,V*v,int i,int j){ return 0.7f*P[i][j] + 0.8f*h->R1(); }
/* left */ float p9(H*h,V*v,int i,int j){ return 0.7f*P[i][j] + 0.8f*(h->R1()-v->x); }
/* left */ float p10(H*h,V*v,int i,int j){ return 0.7f*v->x + 0.8f*g(v->y); }
/* right */ float p11(H*h,V*v,int i,int j){ return 0.7f*g(v->x) + 0.8f*v->y; }
/* left */ float p12(H*h,V*v,int i,int j){ return 0.7f*g(v->x) + 0.8f*g(v->y); }
/* left */ float p13(H*h,V*v,int i,int j){ return 0.7f*v->x - 0.8f*h->R1(); }
/* left */ float p14(H*h,V*v,int i,int j){ return 0.7f*v->x - 0.8f*h->R(); }
/* left */ float p15(H*h,V*v,int i,int j){ return 0.7f*v->x + 0.8f*Sq(v->y); }
/* left */ float p16(H*h,V*v,int i,int j){ return 0.7f*v->x + 0.8f*Ab(v->y); }
/* left */ float p17(H*h,V*v,int i,int j){ return 0.7f*Ab(v->x) + 0.8f*Ab(v->y); }
/* left */ float p18(H*h,V*v,int i,int j){ return 0.7f*v->x + 0.8f*(float)__fabs(v->y); }
/* right */ float p19(H*h,V*v,int i,int j){ return 0.7f*(1.0f+h->R1()) + 0.8f*v->x; }
}

namespace z_ {
struct V { float x,y,z; };
float g(float);
extern float P[4][4];
struct H { int n; float s; float R1(){ return s; } };
/* left */ float p1(H*h,V*v){ return 0.7f*h->R1() - 0.8f*v->x; }
/* left */ float p2(H*h,V*v){ return 0.7f*g(v->y) - 0.8f*v->x; }
/* left */ float p3(H*h,V*v,int i,int j){ return 0.7f*P[i][j] + 0.8f*(float)__fabs(v->x); }
/* right */ float p4(H*h,V*v,int i,int j){ return 0.7f*(float)__fabs(v->x)+0.8f*v->y; }
/* right */ float p5(H*h,V*v,int i,int j){ return 0.7f*(float)__fabs(v->x)+0.8f*P[i][j]; }
/* left */ float p6(H*h,V*v,int i,int j){ float r=h->R1(); return 0.7f*r+0.8f*v->y; }
/* left */ float p7(H*h,V*v,int i,int j){ float r=h->R1(); return 0.7f*r+0.8f*P[i][j]; }
/* right */ float p8(H*h,V*v,int i,int j){ return 0.7f*(v->x+(float)__fabs(v->y))+0.8f*P[i][j]; }
}

/* a local variable set between the two places of a product */
namespace w_ {
struct V { float x,y,z; };
/* 0 */ float w1(const V*a,const V*b,float c,float d){ float t=a->x*b->y+c; if (t==0.0f) return 0.0f; t=1.0f/t; return (a->x*b->y-d)*t; }
/* 2 */ float w2(const V*a,float b,float c,float d){ float t=a->x*b+c; b=t; return a->x*b-d; }
/* 0 */ float w3(const V*a,int n,float c,float d){ float t=0.0f; for(int i=0;i<n;i++){ t+=a[i].x*a[i].y+c; t=t*0.5f; t-=a[i].x*a[i].y-d; } return t; }
/* 0 */ float w4(const V*a,int i,float c,float d){ float t=a[i].x*a[i].y+c; i++; t*=a[i].x*a[i].y-d; return t; }
/* 2 */ float w5(const V*a,float b,float c,float d){ float t=a->x*b+c; b*=c; return t*(a->x*b-d); }
}
