#pragma once
#include "depth_fixture.h"

namespace renderer::depth {
// A small original cargo yard. Submit closed boxes with outward normals
// in one indexed mesh. All distances and colors are independent of game data.
constexpr uint32_t rgb(uint32_t c) {return 0xff000000u|(c&0xff00)|((c&255)<<16)|(c>>16);}
constexpr uint32_t sky=rgb(0x0b1c31);
struct Box {
  Point lo,hi;
  uint32_t color;
};
struct Yard {
  std::vector<Box> boxes;
  Mesh mesh;
  void box(float x,float z,float y,float w,float d,float h,uint32_t color) {
    const float l=x-w/2,r=x+w/2,n=z-d/2,f=z+d/2,t=y+h;
    const auto c=rgb(color);
    boxes.push_back({{l,y,n},{r,t,f},c});
    mesh.quad({l,t,n},{l,t,f},{r,t,n},{r,t,f},c);
    mesh.quad({l,y,n},{r,y,n},{l,y,f},{r,y,f},c,.35f);
    mesh.quad({l,t,n},{r,t,n},{l,y,n},{r,y,n},c,.78f);
    mesh.quad({r,t,f},{l,t,f},{r,y,f},{l,y,f},c,.65f);
    mesh.quad({l,t,f},{l,t,n},{l,y,f},{l,y,n},c,.52f);
    mesh.quad({r,t,n},{r,t,f},{r,y,n},{r,y,f},c,.6f);
  }
  void container(float x,float z,float y,uint32_t color) {
    if (y<.1f) box(x+.12f,z-.11f,.005f,2.17f,1.04f,.012f,0x263746);
    box(x,z,y,2.f,.91f,.84f,color);
    for (int i=-4;i<=4;++i) {
      box(x+i*.213f,z,y+.839f,.064f,.76f,.036f,color);
      box(x+i*.213f,z-.458f,y+.41f,.064f,.039f,.71f,color);
    }
    for (float side:{-.23f,.23f}) box(x-1.012f,z+side,y+.42f,.049f,.036f,.7f,0xc3d2d5);
    box(x+.64f,z-.493f,y+.61f,.32f,.018f,.15f,0xfff3d2);
  }
  Yard() {
    // Pier, painted curbs, crane rails and truck lane.
    box(0,0,-.54f,10.8f,6.8f,.36f,0x20364b);
    box(0,0,-.18f,10.65f,6.65f,.18f,0x546b79);
    for (int i=-5;i<=5;++i) {
      box(i*.94f,-3.26f,.001f,.62f,.1f,.016f,0xf9cf62);
      box(i*.94f,-1.56f,.001f,.48f,.05f,.016f,0xd8e0da);
    }
    for (float x:{-4.98f,4.98f}) box(x,0,.001f,.062f,6.42f,.019f,0xa1c9c5);
    for (float z:{-.55f,2.77f}) {
      box(0,z,.001f,9.7f,.2f,.025f,0x293c4b);
      box(0,z,.027f,9.65f,.058f,.023f,0xb2c4c2);
    }
    container(-3.62f,1.5f,.025f,0x267ead);
    container(-3.62f,1.5f,.91f,0x3ec2bc);
    container(-3.47f,.26f,.025f,0xf27051);
    container(3.36f,1.74f,.025f,0xfeac3b);
    container(3.36f,1.74f,.91f,0xe45642);
    container(3.65f,.6f,.025f,0x3ec2bc);
    // Yellow gantry, glass cab, trolley and a suspended load.
    for (float x:{-1.88f,1.88f}) {
      for (float z:{-.55f,2.77f}) {
        box(x,z,.05f,.59f,.45f,.32f,0x233142);
        box(x,z,.37f,.34f,.32f,3.58f,0xfab739);
        box(x,z,.39f,.36f,.34f,.49f,0xc75a26);
        box(x,z,3.16f,.365f,.35f,.18f,0xffeaa2);
      }
      box(x,1.11f,3.96f,.49f,4.17f,.34f,0xffb332);
      box(x,1.11f,4.3f,.19f,4.06f,.08f,0x48382d);
    }
    for (float z:{.62f,1.58f}) box(0,z,4.39f,4.79f,.31f,.3f,0xffcf4d);
    box(-1.85f,-.32f,3.21f,.94f,.89f,.64f,0xa1f0e4);
    box(-1.85f,-.32f,3.85f,1.01f,.94f,.11f,0xffdd6c);
    box(-.32f,1.1f,4.7f,1.08f,1.55f,.26f,0x425664);
    for (float x:{-1.08f,.44f}) for (float z:{.78f,1.42f})
      box(x,z,2.34f,.039f,.038f,2.4f,0x16283a);
    container(-.32f,1.1f,1.48f,0xf26445);
    box(-.23f,1.08f,.001f,2.1f,.98f,.02f,0x364f60);
    // Tractor and trailer in front of the legs.
    box(-.1f,-2.32f,.19f,3.4f,.89f,.19f,0x233347);
    for (float x:{-1.46f,.01f,1.18f}) for (float z:{-2.76f,-1.88f})
      box(x,z,.01f,.36f,.18f,.36f,0x102231);
    box(-1.31f,-2.32f,.38f,.91f,.9f,.59f,0xe7eee4);
    box(-1.31f,-2.32f,.72f,.94f,.94f,.21f,0x255268);
    box(-1.31f,-2.32f,.97f,.9f,.88f,.075f,0xf9f0c8);
    container(.48f,-2.32f,.38f,0x2187bb);
  }
};

// Perspective camera facing (0,0.65,0). Its orthonormal right, up and
// forward axes are also used below to cast independent verification rays.
constexpr float focal=340.f, sx=4*focal/W, sy=4*focal/H, sz=32.f/31;
constexpr Matrix camera={sx*.8f,0,-sx*.6f,0, sy*.36f,sy*.8f,sy*.48f,-sy*.52f,
                         sz*.48f,-sz*.6f,sz*.64f,sz*(15.89f-1.5f), .48f,-.6f,.64f,15.89f};

// Compare the visible surface to ray/box intersections, independent of the
// GPU's triangle coverage, matrix upload, depth test and draw order.
inline std::string verifyYard(const Yard& yard,std::span<const uint32_t> image,Report& report) {
  if (image.size()!=W*H) return "invalid yard image size";
  unsigned samples=0,hits=0,misses=0;
  for (unsigned y=3;y<H;y+=6) for (unsigned x=3;x<W;x+=6) {
    const float u=(x+.5f-W*.5f)/focal,v=(H*.5f-y-.5f)/focal;
    const Point ray{.48f+.8f*u+.36f*v,-.6f+.8f*v,.64f-.6f*u+.48f*v};
    constexpr Point eye{-7.44f,9.95f,-9.92f};
    float nearest=48.f;
    uint32_t expected=sky;
    for (const auto& b:yard.boxes) {
      // The eye lies to the left of, above and in front of every box.
      if (ray.x<=0 || ray.y>=0 || ray.z<=0) continue;
      float tx=(b.lo.x-eye.x)/ray.x,ty=(b.hi.y-eye.y)/ray.y,tz=(b.lo.z-eye.z)/ray.z;
      float in=std::max({tx,ty,tz});
      if (in>=nearest || in>(b.hi.x-eye.x)/ray.x || in>(b.lo.y-eye.y)/ray.y ||
          in>(b.hi.z-eye.z)/ray.z) continue;
      nearest=in;
      float light=in==tx ? .52f : in==tz ? .78f : 1.f;
      expected=0xff000000u;
      for (unsigned s=0;s<24;s+=8) expected|=unsigned(((b.color>>s)&255)*light+.5f)<<s;
    }
    ++samples;
    hits+=nearest<48.f;
    misses+=!closePixel(image[y*W+x],expected);
  }
  report.log("Yard "+std::to_string(yard.boxes.size())+" boxes, "+
             std::to_string(yard.mesh.elements.size()/3)+" triangles, "+
             std::to_string(hits)+" foreground samples, "+
             std::to_string(misses)+" mismatches of "+std::to_string(samples)+" rays");
  // A few rays can land on an edge rounded to the hardware subpixel grid.
  if (hits<samples/5 || misses>samples/400)
    return std::to_string(misses)+" incorrect visibility samples of "+std::to_string(samples);
  return {};
}

template<class Sweep>
void sceneChecks(Sweep& t,bool ready,bool fast) {
  Yard yard;
  Runner<Sweep> run{t,{},{}};
  Draw mode;
  mode.faces=6; // Clockwise front, cull the hidden back faces of each box.
  const bool visible=t.report.run(Direct,"Z21 perspective cargo yard",ready && t.gpu.healthy(),[&] {
    if (!run.draw(plane(1,sky),{always}) || !run.draw(yard.mesh,mode,camera) || !run.read())
      return run.issue;
    auto result=verifyYard(yard,run.pixels,t.report);
    if (result.empty()) t.scene=std::move(run.pixels);
    return result;
  });
  t.report.scene=t.report.run(Display,"Z22 reverse triangles and present",
      visible && fast && t.gpu.healthy() && t.gpu.depthFast(),[&] {
    const auto& first=t.scene;
    yard.mesh.reverseTriangles();
    mode.fast=true;
    if (!run.draw(plane(1,sky),{always}) || !run.draw(yard.mesh,mode,camera) || !run.read())
      return run.issue;
    unsigned changed=0,different=0;
    for (size_t i=0;i<first.size();++i) {
      if (run.pixels[i]==first[i]) continue;
      ++different;
      if (closePixel(run.pixels[i],first[i])) continue;
      if (++changed<=8) {
        char line[100];
        std::snprintf(line,sizeof(line),"order (%u,%u) %08x -> %08x",unsigned(i%W),unsigned(i/W),
                      unsigned(first[i]),unsigned(run.pixels[i]));
        t.report.log(line);
      }
    }
    t.report.log("Triangle order "+std::to_string(different)+" pixels differ of "+
                 std::to_string(first.size())+", "+std::to_string(changed)+" outside tolerance");
    if (changed) return std::to_string(changed)+" pixels changed with triangle order";
    if (!t.swap(W,H)) return std::string("3D swap failed");
    return ui::checkDisplay(run.pixels,t.capture);
  });
}
}  // namespace renderer::depth
