#pragma once
#include "suite_report.h"
#include "pipeline_replay.h"
#include "pipeline_frames.h"
#include "ra3_overlay.h"

namespace suite {
using namespace fixture;
using ra3::gpu::IndexedUpload;
inline std::string verify(bool value,const char* why) { return value ? "" : why; }

inline void menuChecks(Report& report) {
  using namespace ra3::overlay;
  panel=nullptr;
  Show();
  report.run(Menu,"M1 button and chord logic",true,[] {
    auto tap=[](unsigned b){ Input(b,0,0,0); Input(0,0,0,0); };
    tap(RB); tap(LB); tap(A);
    bool ok=ra3_setting_handheld_540p();
    tap(A);
    tap(B);
    ok=ok && !IsOpen() && !ra3_setting_handheld_540p();
    Input(Start|Back,0,0,100);
    Input(Start|Back,0,0,599);
    ok=ok && !IsOpen();
    Input(Start|Back,0,0,600);
    Input(0,0,0,601);
    return verify(ok && IsOpen(),"menu did not close or reopen as expected");
  });
  Show();
  for (int h:{540,720,1080}) report.run(Menu,"M"+std::to_string(h)+" overlay raster",true,[&] {
    const int w=h*16/9;
    int dirty=0;
    auto* pixels=ra3_menu_picture(w,h,&dirty);
    const bool valid=pixels && dirty && !pixels[0] && !pixels[w*h-1] && pixels[w*h/2+w/2] &&
        ra3_menu_picture(w,h,&dirty)==pixels && !dirty;
    return verify(valid,"bad overlay extent or cache");
  });
}

inline void bindingChecks(Report& report) {
  report.run(Bindings,"S1 shader identity",true,[] {
    using namespace fixture::replay;
    using Stage=xe::ShaderType;
    ra3::gpu::IndexedShaders bank;
    auto words=vertex;
    for (auto& word:words) word=std::byteswap(word);
    if (!bank.add(layout,1,vertex,2,pixel)) return std::string("registration failed");
    auto* original=bank.load(Stage::kVertex,0,words.data(),words.size());
    bool ok=original && bank.load(Stage::kVertex,256,words.data(),words.size())==original &&
            !bank.load(Stage::kPixel,0,words.data(),words.size());
    words[1]^=1;
    return verify(ok && !bank.load(Stage::kVertex,0,words.data(),words.size()),"stale shader reused");
  });
  report.run(Bindings,"S2 packet bounds",true,[] {
    XboxFixture source;
    replay::CommandProcessor processor(source);
    auto packets=replay::streamFor(source);
    if (!processor.run(packets)) return std::string("valid stream rejected");
    packets[3]^=1;
    if (processor.run(packets)) return std::string("unknown shader accepted");
    packets[3]^=1;
    packets.pop_back();
    return verify(!processor.run(packets),"short packet accepted");
  });
  report.run(Bindings,"S3 guest memory bounds",true,[] {
    XboxFixture source;
    source.store(source.ib,uint16_t{4});
    if (source.decode()) return std::string("bad index accepted");
    source.store(source.ib,uint16_t{0});
    source.memory.pop_back();
    return verify(!source.decode(),"short texture accepted");
  });
}

inline IndexedUpload directUpload() {
  IndexedUpload input{};
  input.width=TW;
  input.height=TH;
  input.vertices.resize(sizeof(vertices)/4);
  std::memcpy(input.vertices.data(),vertices,sizeof(vertices));
  input.indices.assign(std::begin(indices),std::end(indices));
  std::memcpy(input.pixelConstants.data(),constants.data(),sizeof(constants));
  input.rgba.resize(TW*TH);
  for (unsigned y=0;y<TH;++y) for (unsigned x=0;x<TW;++x) input.rgba[y*TW+x]=texel(x,y);
  return input;
}

inline std::string compare(const uint32_t* pixels,Frame frame) {
  if (frame==Frame::Normal || frame==Frame::Restored) return checkReadback(pixels,false);
  for (unsigned y=0;y<H;++y) for (unsigned x=0;x<W;++x) {
    auto expected=framePixel(frame,x,y);
    if (pixels[y*W+x]!=expected) {
      char error[90];
      std::snprintf(error,sizeof(error),"(%u,%u) got %08x expected %08x",x,y,
                    unsigned(pixels[y*W+x]),unsigned(expected));
      return error;
    }
  }
  return {};
}

// Shared scheduling on desktop and Switch. Each test is independent except
// for the deliberate updates within a series. Do not stop on a bad pixel.
template<class Runner>
void drawChecks(Report& report,Runner& runner) {
  for (bool fast:{false,true}) {
    std::string mode=fast ? "fast " : "normal ";
    report.run(Direct,"D1 "+mode+"direct",runner.ready(fast),[&] {
      return runner.draw(directUpload(),fast,Frame::Normal);
    });
    report.run(Direct,"D2 "+mode+"registers",runner.ready(fast),[&] {
      const auto upload=XboxFixture{}.decode();
      return upload ? runner.draw(*upload,fast,Frame::Normal) : std::string(upload.error());
    });
    XboxFixture source;
    replay::CommandProcessor processor(source);
    for (auto frame:sequence) {
      bool tiled=frame>=Frame::Tiled && frame<=Frame::BC3;
      report.run(tiled ? Textures : Replay,"P"+std::to_string(int(frame)+1)+" "+mode+frameName(frame),
                 runner.ready(fast),[&] {
        prepareFrame(source,frame);
        auto upload=processor.run(replay::streamFor(source));
        return upload ? runner.draw(*upload,fast,frame) : std::string(upload.error());
      });
    }
  }
  report.run(Reuse,"U1 repeated uploads",runner.ready(false) && runner.ready(true),[&] {
    auto data=directUpload();
    for (unsigned i=0;i<24;++i) {
      const auto frame=i%2 ? Frame::Restored : Frame::Changed;
      data.rgba[0]=i%2 ? texel(0,0) : 0xff00ff00u;
      auto error=runner.draw(data,(i/2)%2,frame);
      if (!error.empty()) return "frame "+std::to_string(i+1)+" "+error;
    }
    return std::string{};
  });
}

inline bool closePixel(uint32_t a,uint32_t b,unsigned tolerance=1) {
  for (int s=0;s<32;s+=8)
    if (unsigned(std::abs(int((a>>s)&255)-int((b>>s)&255)))>tolerance) return false;
  return true;
}
// At an exact texel boundary the interpolator may round to either side.
inline bool scaledPixel(unsigned x,unsigned y,unsigned w,unsigned h,uint32_t pixel) {
  unsigned sx=(2*x+1)*W, sy=(2*y+1)*H;
  unsigned a=sx/(2*w), b=sy/(2*h);
  bool left=a && sx%(2*w)==0, up=b && sy%(2*h)==0;
  return pixel==expectedPixel(a,b) || (left && pixel==expectedPixel(a-1,b)) ||
         (up && pixel==expectedPixel(a,b-1)) || (left && up && pixel==expectedPixel(a-1,b-1));
}
}  // namespace suite
