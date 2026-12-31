#include "world_draw.h"
#include "batch_state.h"
#include "image_pool.h"
#include <cassert>
#include <cstdio>
#include <memory>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

using namespace ra3::gpu::screen;
using namespace rex::graphics;
constexpr unsigned W=1280,H=720;
static_assert(W==width && H==height);

static void bind(Registers& r,unsigned slot,const Fetch& tf) {
  std::memcpy(&r[XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0+slot*6],&tf,sizeof(tf));
}
static Fetch descriptor(uint32_t w,uint32_t h,uint32_t base,Format format) {
  Fetch f{};
  f.type=xe::FetchConstantType::kTexture;
  f.dimension=xe::DataDimension::k2DOrStacked;
  f.format=format;
  f.pitch=w/32;
  f.base_address=base>>12;
  f.size_2d.width=w-1;
  f.size_2d.height=h-1;
  f.swizzle=xe::XE_GPU_TEXTURE_SWIZZLE_RGBA;
  return f;
}

int main(int argc,char** argv) {
#ifdef _WIN32
  assert(_setmode(_fileno(stdin),_O_BINARY)!=-1);
#endif
  auto file=std::make_unique<Registers>();
  auto& regs=*file;
  regs[XE_GPU_REG_RB_MODECONTROL]=4;
  regs[XE_GPU_REG_VGT_DRAW_INITIATOR]=(4u<<16)|(2u<<6)|13u;
  using P=xe::PrimitiveType;
  assert(candidate(regs,P::kQuadList,4,false,false));
  assert(!candidate(regs,P::kQuadList,4,true,false));
  assert(!candidate(regs,P::kQuadList,4,false,true));
  assert(!candidate(regs,P::kTriangleList,6,false,false));
  Frame frame;
  IntroTiming timing;
  for (unsigned i=0;i<60;++i) assert(!timing.menu());
  timing.frame(1000,true);
  timing.frame(1999,false);
  timing.frame(2000,true);
  for (unsigned i=0;i<29;++i) assert(!timing.menu());
  timing.frame(91000,true);
  for (unsigned i=0;i<29;++i) assert(!timing.menu());
  assert(timing.menu() && !timing.menu());
  timing.frame(92000,true);
  assert(timing.elapsed==90000 && timing.seconds[0].flips==2 && timing.seconds[0].changes==1);
  assert(timing.seconds[1].flips==1 && timing.seconds[1].changes==1);
  {
    uint8_t src[]={1,2,3,4,0,0,0,0,5,6,7,8};
    const uint8_t topDown[]={5,6,7,8,1,2,3,4};
    Plane padded{std::as_bytes(std::span(src)),8,0,false};
    assert(padded.matches(topDown,4,2));
    src[6]=42;
    assert(padded.matches(topDown,4,2));
    src[11]=42;
    assert(!padded.matches(topDown,4,2));
  }
  std::vector<uint8_t> data(5*1024*1024);
  for (unsigned n:{0u,1u,63u,64u,127u,255u,256u,257u,511u,512u,1025u}) {
    std::vector<std::byte> a(n+2),b(n+3);
    auto same=[&]{return ra3::gpu::ui::equalBytes(a.data()+1,b.data()+2,n);};
    b[n+2]=std::byte{1};
    assert(same());
    for (unsigned i=0;i<n;++i) {
      b[i+2]=std::byte{128};
      assert(!same());
      b[i+2]=std::byte{0};
    }
  }
  auto read=[&](uint32_t a,size_t n)->std::span<const std::byte>{
    if (a>data.size() || n>data.size()-a) return {};
    return std::as_bytes(std::span(data).subspan(a,n));
  };
  constexpr uint32_t addr=0x1000;
  auto rgb=descriptor(W,H,addr,Format::k_8_8_8_8);
  rgb.swizzle=XE_GPU_MAKE_TEXTURE_SWIZZLE(B,G,R,1);
  rgb.mip_max_level=15;
  bind(regs,0,rgb);
  unsigned images=0;
  std::vector<uint8_t> source(W*H*3);
  while (std::fread(source.data(),1,source.size(),stdin)==source.size()) {
    for (unsigned i=0;i<W*H;++i)
      std::memcpy(data.data()+addr+4*i,source.data()+i*3,3);
    assert(frame.capture(regs,bootPixel,read) && frame.source==Source::Image);
    for(unsigned i=0;i<W*H;++i) {
      const auto* p=source.data()+3*i;
      assert(frame.pixels[i]==(0xff000000u|(unsigned(p[0])<<16)|(p[1]<<8)|p[2]));
    }
    ++images;
    frame.reset();
    const auto* decoded=frame.pixels.data();
    assert(!frame.imageBytes.empty() && frame.capture(regs,bootPixel,read));
    assert(frame.pixels.data()==decoded && frame.pixels.size()==W*H);
    frame.reset();
    assert(!frame.capture(regs,bootPixel,[&](uint32_t a,size_t n){return read(a,n-1);}));
    const auto last=frame.pixels.back();
    data[addr+4*(W*H-1)]^=1;
    assert(frame.capture(regs,bootPixel,read) && frame.pixels.back()==(last^0x10000u));
    frame.reset();
  }
  assert(images==5);
  std::printf("PASS: %u 720p title screens, %u pixels, opaque BGRA and level zero.\n",images,images*W*H);
  rgb.format=Format::k_2_10_10_10_AS_16_16_16_16;
  rgb.swizzle=xe::XE_GPU_TEXTURE_SWIZZLE_RGBA;
  const uint32_t packed=1023u|(512u<<10)|(3u<<30);
  std::memcpy(data.data()+addr,&packed,4);
  auto scanout=color(rgb,read);
  assert(scanout && scanout->front()==0xff0080ffu);
  regs[XE_GPU_REG_VGT_DRAW_INITIATOR]=(6u<<16)|(2u<<6)|4u;
  assert(candidate(regs,P::kTriangleList,6,false,false));
  regs[XE_GPU_REG_RB_MODECONTROL]=6;
  assert(!candidate(regs,P::kTriangleList,6,false,false));
  regs[XE_GPU_REG_RB_MODECONTROL]=4;
  for (bool tiled:{false,true}) {
    std::fill(data.begin(),data.end(),0);
    constexpr uint32_t addresses[]={addr,0x200000,0x300000};
    for (unsigned slot=0;slot<3;++slot) {
      auto w=slot ? W/2 : W;
      auto h=slot ? H/2 : H;
      auto f=descriptor(w,h,addresses[slot],Format::k_8);
      f.tiled=tiled;
      f.endianness=xe::Endian::k8in32;
      const unsigned pitch=slot ? 768 : W;
      f.pitch=pitch/32;
      bind(regs,slot,f);
      for (unsigned y=0;y<h;++y) for (unsigned x=0;x<w;++x) {
        unsigned pos=tiled ? texture_util::GetTiledOffset2D(x,y,pitch,0) : y*pitch+x;
        unsigned code=slot==1 ? 90 : slot==2 ? 240 : (x<W/2 ? 81 : 16);
        data.at(addresses[slot]+(pos^3))=y>=h/2 ? (slot ? 128 : 235) : code;
      }
    }
    assert(frame.capture(regs,videoPixel,read) && frame.source==Source::Video);
    assert(frame.yuv.size()==W*H*3/2 && frame.yuv[0]==235 && frame.yuv[(H-1)*W]==81);
    MovieHistory history;
    assert(!history.matches(frame) && frame.imageBytes.empty());
    history.remember(frame);
    if (!tiled) {
      for (unsigned slot=0;slot<3;++slot) {
        auto native=regs.GetTextureFetch(slot);
        native.endianness=xe::Endian::kNone;
        bind(regs,slot,native);
      }
      assert(frame.capture(regs,videoPixel,read,history.last) && frame.repeated && history.matches(frame));
      data[addresses[2]+3]^=1;
      assert(frame.capture(regs,videoPixel,read,history.last) && !frame.repeated && !history.matches(frame));
      data[addresses[2]+3]^=1;
      assert(frame.capture(regs,videoPixel,read,history.last) && frame.repeated);
      history.restore(frame);
      assert(!frame.repeated && frame.yuv.size()==W*H*3/2);
      history.remember(frame);
    }
    assert(frame.capture(regs,videoPixel,read) && history.matches(frame));
    frame.yuv.back()^=1;
    assert(!history.matches(frame));
    frame.yuv.back()^=1;
    ++frame.matrix.rgb[0].bias;
    assert(!history.matches(frame));
    --frame.matrix.rgb[0].bias;
    history.held=4;
    assert(history.matches(frame));
    history.reset();
    assert(!history.matches(frame));
    assert(frame.yuv[W*H]==128 && frame.yuv[W*H+W*H/4-1]==90 && frame.yuv.back()==240);
    frame.convert();
    assert(frame.pixels.front()==0xffffffffu && frame.pixels[(H-1)*W]==0xff0000ffu);
    assert(frame.pixels.back()!=frame.pixels[(H-1)*W]);
    assert(!frame.capture(regs,videoPixel,[&](uint32_t a,size_t n){return read(a,n-1);}));
    bind(regs,2,regs.GetTextureFetch(1));
    assert(!frame.capture(regs,videoPixel,read));
    frame.reset();
    assert(frame.source==Source::None && frame.pixels.empty());
  }
  std::puts("PASS: quads, triangle lists, RGB10A2, flipped linear/tiled 4:2:0, endian, truncated and overlapping inputs.");
  using namespace ra3::gpu;
  {
    // A combat burst fits in one list. Bytes and slots are independent
    // limits, and the large light pass can still start at the old threshold.
    static_assert(BatchLimits::shadowStart==384);
    unsigned used=512*1024;
    for (unsigned i=0;i<900;++i) {
      assert(!BatchLimits::full(i,used,8192));
      used+=8192;
    }
    assert(BatchLimits::full(BatchLimits::slots,used,1));
    assert(!BatchLimits::full(1,BatchLimits::capacity-256,256));
    assert(BatchLimits::full(1,BatchLimits::capacity-256,257));
    int tex=0,mask=0;
    const DrawBindings first{{&tex,&mask,{1,2,0}},128,256,512};
    auto match=first.reuse(first,true,true);
    assert(match.images && match.vertices && match.indices);
    auto reset=first.reuse(first,false,true);
    assert(!reset.images && !reset.vertices && !reset.indices);
    assert(!first.reuse(first,true,false).vertices);
    auto next=first;
    next.images.samplers[1]=0;
    next.bytes+=4;
    next.indices+=2;
    auto changed=next.reuse(first,true,true);
    assert(!changed.images && !changed.vertices && !changed.indices);
    next=first;
    next.images.second=nullptr;
    next.vertices+=4;
    auto different=next.reuse(first,true,true);
    assert(!different.images && !different.vertices && different.indices);
    assert(!DrawBindings{}.reuse({},true,true).images);
    std::puts("PASS: combat burst, independent upload limits and binding invalidation.");
  }
  {
    using BankView=world::NativeBank;
    assert(BankView::pageMask({})==0xffff);
    uint8_t tag[]={'C','1',0x81,0x40,0x7e,0xbf};
    assert(BankView::pageMask(tag)==0x4081);
    assert(!BankView::pageMask(std::span(tag).first(5)));
    tag[3]^=1;
    assert(!BankView::pageMask(tag));
    world::Bank source{},out{};
    std::array<uint32_t,16> camera{};
    for (unsigned i=0;i<source.size();++i) source[i]=i+1;
    camera.fill(77777);
    for (unsigned mask:{0u,1u,0x80u,0x8000u,0x4081u,0xaaaaU,0x5555u,0xffffu}) {
      for (bool shadow:{false,true}) {
        out.fill(0xdeadbeef);
        BankView{source.data(),shadow ? camera.data() : nullptr,uint16_t(mask)}.upload(out.data());
        for (unsigned i=0;i<out.size();++i) {
          const bool projected=shadow && i>=119*4 && i<123*4;
          assert(out[i]==(projected ? 77777u : mask&(1u<<(i/64)) ? i+1 : 0xdeadbeefu));
        }
      }
    }
    std::puts("PASS: sparse constant pages, complete fallback and shadow projection.");
  }
  {
    struct Block {
      std::unique_ptr<unsigned> size;
      size_t getSize() const { return *size; }
      Block& operator=(std::nullptr_t) { size.reset(); return *this; }
    };
    ImagePool<Block> pool;
    Block a{std::make_unique<unsigned>(4096)},b{std::make_unique<unsigned>(8192)};
    Block huge{std::make_unique<unsigned>(4*1024*1024)};
    auto* id=a.size.get();
    pool.release(a);
    pool.release(b);
    pool.release(huge);
    assert(!a.size && !b.size && huge.size && !pool.take(2048).size);
    auto first=pool.take(4096);
    assert(first.size.get()==id && !pool.take(4096).size);
    pool.clear();
    assert(!pool.take(8192).size);
    pool.release(huge);
    assert(!huge.size);
    pool.release(first);
    assert(first.size.get()==id);
    pool.clear();
    for (unsigned i=0;i<17;++i) {
      Block small{std::make_unique<unsigned>(4096)};
      pool.release(small);
      assert(bool(small.size)==(i==16));
    }
    std::puts("PASS: retired image inventory, size matching, ownership and allocation limits.");
    pool.clear();
    assert(pool.storageBytes()==0);
    Block image{std::make_unique<unsigned>(65536)};
    auto* original=image.size.get();
    Block retained;
    unsigned holds=0,drains=0;
    bool current=false,canHold=true,canDrain=false;
    auto hold=[&](Block& block,bool recording) {
      assert(recording==current);
      ++holds;
      if (!canHold) return false;
      retained=std::move(block);
      return true;
    };
    auto drain=[&](bool recording) {
      assert(recording==current);
      ++drains;
      return canDrain;
    };
    for (bool recording:{true,false}) {
      current=recording;
      assert(pool.retire(image,current,!current,hold,drain));
      assert(!image.size && retained.size.get()==original && !pool.take(65536).size);
      image=std::move(retained);
    }
    assert(holds==2 && !drains);
    canHold=false;
    assert(!pool.retire(image,false,true,hold,drain));
    assert(image.size.get()==original && !pool.storageBytes());
    canDrain=true;
    assert(pool.retire(image,false,true,hold,drain));
    assert(!image.size && pool.storageBytes()==65536 && !pool.take(32768).size);
    image=pool.take(65536);
    for (unsigned i=0;i<10000;++i) {
      assert(pool.retire(image,false,false,hold,drain));
      image=pool.take(65536);
      assert(image.size.get()==original && pool.storageBytes()==0);
    }
    assert(drains==2 && holds==4);
    for (unsigned i=1;i<=16;++i) {
      Block menu{std::make_unique<unsigned>(4096*i)};
      pool.release(menu);
    }
    Block map{std::make_unique<unsigned>(256*1024)};
    assert(pool.retire(map,false,false,hold,drain));
    assert(!map.size && !pool.take(4096).size && pool.take(8192).size);
    auto fromPool=pool.take(256*1024);
    assert(fromPool.size && *fromPool.size==256*1024);
    Block large{std::make_unique<unsigned>(4*1024*1024)};
    assert(pool.retire(large,false,false,hold,drain));
    assert(!large.size && pool.storageBytes()==4*1024*1024);
    Block oversized{std::make_unique<unsigned>(4*1024*1024+4096)};
    assert(pool.retire(oversized,false,false,hold,drain));
    assert(oversized.size && pool.take(4*1024*1024).size && !pool.storageBytes());
    std::puts("PASS: live image retention, failed fence, exact reuse and 10000 idle replacements.");
  }
  {
    Inset inset;
    for (unsigned w:{288u,512u}) for (bool tiled:{false,true}) {
      const unsigned addresses[]={addr,0x200000,0x300000};
      for (unsigned i=0;i<3;++i) {
        unsigned cols=i ? w/2 : w,rows=i ? 144 : 288,pitch=(cols+255)&~255u;
        auto tf=descriptor(cols,rows,addresses[i],Format::k_8);
        tf.pitch=pitch/32;
        tf.tiled=tiled;
        tf.endianness=xe::Endian::k8in32;
        bind(regs,i,tf);
        for (unsigned y=0;y<rows;++y) for (unsigned x=0;x<cols;++x) {
          auto offset=tiled ? unsigned(texture_util::GetTiledOffset2D(x,y,pitch,0)) : pitch*y+x;
          data.at(addresses[i]+(offset^3))=uint8_t(x+3*y+7*i);
        }
      }
      assert(!frame.capture(regs,videoPixel,read) && frame.source==Source::None);
      assert(inset.capture(regs,read));
      for (unsigned i=0;i<3;++i) {
        const auto bytes=std::as_bytes(std::span(inset.planes[i]));
        const unsigned cols=i ? w/2 : w,rows=i ? 144 : 288;
        assert(bytes.size()==cols*rows && std::to_integer<int>(bytes[0])==int(7*i));
        assert(bytes.back()==std::byte((cols-1+3*(rows-1)+7*i)&255));
      }
      assert(!inset.capture(regs,[&](uint32_t a,size_t n){return read(a,n-1);}));
      bind(regs,2,regs.GetTextureFetch(1));
      assert(!inset.capture(regs,read));
    }
    assert(!Inset::supported(W,H) && !Inset::supported(289,288));
    std::puts("PASS: 288-square and 512-wide insets keep original UV order, padding, tile and endian rules.");
  }
  {
    terrain::Cache grids;
    std::vector<uint32_t> table(terrain::tableWords);
    const std::array<uint16_t,6> faces{0,1,2,2,3,0};
    auto reference=table;
    assert(terrain::expand(reference,faces));
    auto first=grids.get(table,faces);
    assert(first && first->vertices==reference && grids.hits==0);
    assert(grids.get(table,faces)==first && grids.hits==1);
    auto invalid=faces;
    invalid.back()=4;
    assert(!grids.get(table,invalid));
    table[terrain::cellWords+1]=0x120000;
    reference=table;
    assert(terrain::expand(reference,faces));
    assert(grids.get(table,faces)->vertices==reference && grids.hits==1);
    table.back()=4;
    reference=table;
    assert(terrain::expand(reference,faces));
    assert(grids.get(table,faces)->vertices==reference && grids.hits==1);
    assert(!grids.get(table,{}));
    std::puts("PASS: terrain reuse rejects changed heights, index topology and compacted bases.");
  }
  {
    terrain::Cache grids;
    terrain::UploadCache gpu;
    std::vector<uint8_t> bytes(gpu.storageBytes,0xa5);
    std::vector<uint32_t> table(terrain::tableWords);
    std::vector<uint16_t> faces;
    for (unsigned i=0;i<terrain::cells*4;i+=4)
      for (unsigned v:{0,1,2,2,3,0}) faces.push_back(uint16_t(i+v));
    auto check=[&](const terrain::Patch* patch) {
      auto* p=bytes.data()+patch->slot*gpu.stride;
      assert(!std::memcmp(p,patch->vertices.data(),patch->vertices.size()*4));
      assert(!std::memcmp(p+gpu.vertexBytes,patch->faces.data(),patch->faces.size()*2));
    };
    // Fill every slice to the end, including the last index in slot 95.
    for (unsigned i=0;i<terrain::patchCount;++i) {
      table[terrain::cellWords]=i;
      auto* patch=grids.get(table,faces);
      assert(patch && patch->slot==i);
      assert(gpu.bind(*patch,bytes.data(),0,false));
      check(patch);
    }
    const auto original=bytes;
    table[terrain::cellWords]=0;
    auto* hit=grids.get(table,faces);
    assert(gpu.bind(*hit,bytes.data(),1,true) && gpu.hits==1 && gpu.savedBytes==gpu.stride);
    // Recycle slot 1 under a fence. Neither the old mesh nor its indices
    // may change until its last reader retires.
    std::swap(faces[0],faces[1]);
    auto* next=grids.get(table,faces);
    assert(next && next->slot==1 && !gpu.bind(*next,bytes.data(),1,true));
    assert(!gpu.bind(*next,nullptr,1,false) && bytes==original);
    assert(gpu.bind(*next,bytes.data(),1,false));
    check(next);
    const auto saved=bytes;
    for (unsigned i=0;i<terrain::patchCount-2;++i) {
      table[terrain::cellWords]=i+1000;
      assert(grids.get(table,faces));
    }
    table[terrain::cellWords]=2000;
    next=grids.get(table,faces);
    assert(next && next->slot==0);
    assert(!gpu.bind(*next,bytes.data(),1,false));
    assert(!gpu.bind(*next,bytes.data(),2,true) && bytes==saved);
    assert(gpu.bind(*next,bytes.data(),2,false));
    check(next);
    assert(gpu.bypasses==4 && gpu.uploads==terrain::patchCount+2);
    std::puts("PASS: terrain vertices and indices survive eviction during recording and in flight.");
  }
  world::Pacing pace;
  {
    world::Reports reports;
    assert(reports.push("start\n"));  // close the first snapshot right away
    assert(reports.pending=="start\n" && reports.fresh);
    reports.saved();
    assert(!reports.fresh && reports.pending.empty());
    for (unsigned i=0;i<4;++i) assert(!reports.push("a\n"));
    assert(reports.push("end\n") && reports.pending=="a\na\na\na\nend\n");
    reports.saved();
    assert(reports.pending.empty());
    for (unsigned i=6;i<world::Reports::limit;++i) if (reports.push("row\n")) reports.saved();
    assert(!reports.push("extra\n") && reports.pending.empty());
  }
  pace.presented(100000,false);
  pace.presented(133000,true);
  pace.presented(183000,false);
  assert(pace.window.lights==1 && pace.window.lightUs==33000);
  assert(pace.window.others==1 && pace.window.otherUs==50000);
  assert(1==pace.window.over50 && !pace.window.over100 && pace.window.longest==50000);
  pace.window={};
  pace.presented(283000,true);
  pace.last=0; // menu, loading screen or a failed presentation
  pace.presented(9000000,false);
  assert(pace.window.lights==1 && !pace.window.others && pace.window.longest==100000);
  assert(pace.window.over50==1 && pace.window.over100==1);
  std::puts("PASS: presentation gaps across reports, shadow refreshes, thresholds and menu reset.");
  {
    world::Pacing adaptive;
    for (unsigned i=1;i<=31;++i) adaptive.presented(i*44000, false);
    assert(adaptive.busy);
    for (unsigned i=0;i<30;++i) adaptive.presented(adaptive.last+36500, false);
    assert(adaptive.busy);
    for (unsigned i=0;i<30;++i) adaptive.presented(adaptive.last+33000, false);
    assert(!adaptive.busy);
    world::LightHistory reuse;
    reuse.ground=reuse.valid=reuse.rendered=true;
    assert(reuse.advance(true,true) && reuse.remaining==5);
    assert(!reuse.advance(false,true));
    assert(world::mobileCaster(0xD38A4D72B8D19AEBull));
    assert(world::mobileCaster(0xF0726921B600A976ull));
    assert(!world::mobileCaster(0));
    std::array<uint32_t,1024> caster{};
    for (unsigned f=1;f<=12;++f) {
      caster.fill(f);
      world::NativeBank view{caster.data()};
      reuse.caster(view);
      world::Bank uploaded{};
      view.upload(uploaded.data());
      for (unsigned i=0;i<uploaded.size();++i) {
        const bool camera=i>=119*4 && i<123*4;
        assert(uploaded[i]==(camera ? 1+(f-1)/6*6 : f));
        assert(caster[i]==f);
      }
      reuse.rendered=reuse.ground=true;
      reuse.terrain(caster);
      assert(reuse.advance(true,true)==(f%6!=0));
    }
  }
  {
    ui::MaterialScan check;
    std::vector<std::byte> bytes(131072),source(bytes);
    for (unsigned frame=1;frame<=4;++frame) assert(check.matches(source,bytes,frame));
    source[8000]=std::byte{3};
    for (unsigned frame=5;frame<8;++frame) assert(check.matches(source,bytes,frame));
    assert(!check.matches(source,bytes,8));
    bytes=source;
    for (unsigned frame=9;frame<=12;++frame) assert(check.matches(source,bytes,frame));
    source.back()=std::byte{1};
    assert(!check.matches(source,bytes,13));
    bytes=source;
    for (unsigned frame=14;frame<=17;++frame) assert(check.matches(source,bytes,frame));
    source[8001]=std::byte{7};
    assert(!check.matches(source,bytes,19));
  }
  {
    ui::TextureScan worker;
    assert(worker.start());
    ui::MaterialScan serial,parallel;
    std::vector<std::byte> bytes(1024*1024),source(bytes);
    for (unsigned frame=1;frame<=80;++frame) {
      if (frame%9==0) source[(frame*53817)%source.size()]^=std::byte{1};
      const auto hit=serial.matches(source,bytes,frame);
      assert(parallel.matches(source,bytes,frame,&worker)==hit);
      assert(serial.last==parallel.last && serial.stable==parallel.stable);
      if (!hit) bytes=source;
    }
    assert(worker.stats.splitBytes && worker.stats.serialBytes);
  }

  for (unsigned n:{1u,2u,3u,4u,7u,8u,9u,15u,16u,19u,606u,9867u,65535u}) {
    std::vector<std::byte> input(1+n*4);
    auto* src=input.data()+1;
    for (unsigned i=0;i<n*4;++i) src[i]=std::byte((17*i+(i>>3)+53)%251);
    for (bool swap:{false,true}) {
      std::vector<uint16_t> expected(n),actual(n);
      std::memcpy(expected.data(),src,n*2);
      if (swap) for (auto& v:expected) v=std::byteswap(v);
      const auto [lo,hi]=swap ? ui::indices16<true>(src,actual) : ui::indices16<false>(src,actual);
      assert(lo==*std::min_element(expected.begin(),expected.end()));
      assert(hi==*std::max_element(expected.begin(),expected.end()));
      for (auto& v:expected) v=uint16_t(v-lo);
      assert(actual==expected);
    }
    for (auto order:{xe::Endian::kNone,xe::Endian::k8in16,xe::Endian::k8in32,xe::Endian::k16in32}) {
      std::vector<uint32_t> actual(n);
      world::copyWords(actual.data(),src,n,order);
      for (unsigned i=0;i<n;++i) {
        uint32_t word;
        std::memcpy(&word,src+i*4,4);
        assert(actual[i]==xe::GpuSwap(word,order));
      }
    }
  }
  std::puts("PASS: unaligned mesh blocks and tails match scalar decoding through 65535 indices.");
  {
    ui::IndexCache lists;
    std::vector<std::byte> source(ui::IndexCache::limit+2);
    std::vector<uint16_t> result;
    for (unsigned i=0;i<source.size();++i) source[i]=std::byte((i*31+i/11)%251);
    assert(!lists.decode(0,source,false,result));
    assert(!lists.decode(0,std::span(source).first(254),false,result));
    assert(!lists.decode(0,std::span(source).first(257),false,result));
    for (unsigned bytes:{256u,258u,1536u,ui::IndexCache::limit}) {
      auto view=std::span(source).subspan(1,bytes);
      for (bool swap:{true,false}) {
        auto* e=lists.decode(0x10002,view,swap,result);
        assert(e && !e->resident && e->writable(41,true));
        assert(e->offset+bytes<=ui::IndexCache::storageBytes && result.size()==bytes/2);
        for (size_t i=0;i<result.size();++i) {
          uint16_t id;
          std::memcpy(&id,view.data()+2*i,2);
          assert(result[i]+e->lo==(swap ? std::byteswap(id) : id));
        }
        e->resident=e->occupied=true;
        e->reader=41;
        assert(lists.decode(0x10002,view,swap,result)==e && result.empty());
        view.back()^=std::byte{1};
        assert(!lists.decode(0x10002,view,swap,result) && e->resident);
        lists.clock+=1024;
        assert(lists.decode(0x10002,view,swap,result)==e && !e->resident);
        assert(!result.empty() && !e->writable(41,false) && !e->writable(42,true));
        assert(e->writable(42,false) && e->writable(43,true));
        // A fallback arena upload cannot make the older GPU slice valid.
        assert(!lists.decode(0x10002,view,swap,result) && !result.empty());
        view.back()^=std::byte{1};
      }
    }
    std::puts("PASS: index snapshots, byte order, exact tails, arena fallback and pending readers.");
  }
  {
    // Four different addresses that map to one bucket must retain their
    // original GPU contents when another list competes for a recently used slot.
    ui::IndexCache lists;
    std::vector<uint16_t> decoded;
    std::array<std::byte,384> bytes{};
    std::array<uint32_t,5> addresses{};
    unsigned found=0;
    for (uint32_t a=2;found<addresses.size();a+=2)
      if (((((a>>1)^uint32_t(bytes.size()))*2654435761u)>>27)==0) addresses[found++]=a;
    for (unsigned i=0;i<4;++i) {
      bytes[0]=std::byte(i);
      auto* entry=lists.decode(addresses[i],bytes,false,decoded);
      assert(entry && !entry->resident && entry->offset==i*lists.limit);
      entry->occupied=entry->resident=true;
    }
    assert(!lists.decode(addresses.back(),bytes,false,decoded));
    for (unsigned i=0;i<4;++i) {
      bytes[0]=std::byte(i);
      auto* entry=lists.decode(addresses[i],bytes,false,decoded);
      assert(entry && entry->resident && decoded.empty());
    }
    lists.clock+=1024;
    auto* replacement=lists.decode(addresses.back(),bytes,false,decoded);
    assert(replacement && !replacement->offset && !replacement->resident && !decoded.empty());
    std::puts("PASS: busy index lists survive collisions and old slots can be reused.");
  }
  const auto m=frame.matrix.normalized();
  for (unsigned channel=0;channel<3;++channel) {
    auto* row=&m[channel*4];
    float value=std::clamp(row[0]*81+row[1]*90+row[2]*240+row[3]*255,0.f,255.f);
    assert(std::abs(value-(channel==0 ? 255.f : 0.f))<1.f);
  }
  // Exact texture layouts logged after Skip, with synthetic data at a local address.
  const uint32_t layouts[][4]={
    {0x00804802,0x86,0,0x00a80c14},{0x90004802,0x54,0x007fe7ff,0x00a80d10},
    {0x84004802,0x54,0x000fe1ff,0x00a80d10},{0x90004802,0x86,0x0007e7ff,0x00a80c14},
    {0x82004802,0x54,0x000060ff,0x00a80d10},{0x90004802,0x54,0x00ffe7ff,0x00a80d10},
    {0xa0004802,0x54,0x007fefff,0x00a80d10},{0x88004802,0x54,0x000fe3ff,0x00a80d10},
    {0x88004802,0x54,0x007fe3ff,0x00a80d10}
  };
  std::fill(data.begin(),data.end(),0);
  ui::Atlas cache;
  IndexedUpload batch{};
  {
    const auto bars=world::material(0xFE6FAA91ADC60734ull);
    const auto cliffs=world::material(0x3C18898F6C54249Aull);
    assert(bars && bars->pass==world::Pass::Surface && bars->texture==2);
    assert(cliffs && cliffs->pass==world::Pass::Surface && cliffs->texture==3);
    const auto caster=world::material(0xD6122803D724FB48ull);
    assert(caster && caster->shadow() && caster->cutout && caster->texture==0);
    // The same BC3 atlas is shared by the normal-mapped cage and the gate.
    auto atlas=std::bit_cast<Fetch>(std::array<uint32_t,6>{0x82000002,addr|0x54,0x001fe0ff,0xd10,0x140,0x10a00});
    assert(cache.prepare(atlas,read,batch,false,true) && batch.rgba.size()*4==65536);
    assert(cache.prepare(atlas,read,batch,true,true) && batch.rgba.empty());
    auto repeat=atlas;
    repeat.clamp_x=xe::ClampMode::kClampToEdge;
    repeat.lod_bias=5;
    repeat.min_filter=xe::TextureFilter(1);
    assert(ui::sameImage(atlas,repeat));
    assert(cache.prepare(repeat,read,batch,true,true) && batch.rgba.empty());
    assert(!std::memcmp(&cache.descriptor,&repeat,sizeof(repeat)));
    data[addr+34567]^=0x40;
    assert(cache.prepare(atlas,read,batch,true,true) && !batch.rgba.empty());
    data[addr+34567]^=0x40;
    auto opaque=atlas;
    opaque.swizzle=XE_GPU_MAKE_TEXTURE_SWIZZLE(R,G,B,1);
    assert(!ui::sameImage(atlas,opaque));
    struct Slot { ui::Atlas source; uint32_t checked=0; bool cleaned=false; };
    std::array<Slot,3> slots{};
    uint8_t hint=0;
    slots[0].source.descriptor=atlas;
    slots[0].source.used=4;
    slots[0].checked=42;
    slots[0].source.scan.stable=4;
    assert(ui::atlasSlot(slots,hint,repeat,false,nullptr,nullptr)==&slots[0]);
    assert(ui::atlasSlot(slots,hint,opaque,false,nullptr,nullptr)==&slots[1]);
    assert(!slots[0].checked && !slots[0].source.scan.stable);
    slots[1].source.descriptor=opaque;
    slots[1].source.used=5;
    assert(ui::atlasSlot(slots,hint,atlas,false,nullptr,nullptr)==&slots[0]);
    assert(ui::atlasSlot(slots,hint,atlas,true,nullptr,nullptr)==&slots[2]);
    assert(ui::atlasSlot(slots,hint,atlas,false,&slots[0],&slots[2])==&slots[1]);
    std::puts("PASS: sampler-only image reuse, changed bytes, alternate swizzles and pinned atlases.");
    std::puts("PASS: cage, cliff and caster bindings, shared 256x256 BC3 props atlas.");
  }
  {
    auto mask=descriptor(128,128,addr,Format::k_4_4_4_4);
    mask.swizzle=XE_GPU_MAKE_TEXTURE_SWIZZLE(B,G,R,A);
    for (bool tiled:{false,true}) for (unsigned endian=0;endian<4;++endian) {
      mask.tiled=tiled;
      mask.endianness=xe::Endian(endian);
      const unsigned word=xe::GpuSwap(0x1234abcdu,mask.endianness);
      const unsigned offset=tiled ? texture::util::GetTiledOffset2D(66,125,128,1) : (125*128+66)*2;
      std::memcpy(data.data()+addr+offset,&word,4);
      assert(cache.prepare(mask,read,batch,false));
      assert(batch.rgba[125*128+66]==0xaaddccbbu && batch.rgba[125*128+67]==0x11443322u);
      assert(cache.prepare(mask,read,batch,true) && batch.rgba.empty());
      assert(!cache.prepare(mask,[&](uint32_t a,size_t n){return read(a,n-1);},batch,false));
    }
    std::puts("PASS: 128x128 BGRA4444 laser masks, linear and tiled, all four byte orders.");
  }
  for (unsigned n:{0u,1u,63u,64u,65u,255u,256u,511u,4096u}) {
    std::vector<std::byte> a(n+1),b(n+3);
    assert(ui::equalBytes(a.data()+1,b.data()+3,n));
    for (unsigned i=0;i<n;++i) {
      a[i+1]=std::byte{128};
      assert(!ui::equalBytes(a.data()+1,b.data()+3,n));
      a[i+1]=std::byte{};
    }
  }
  {
    // Glyph coverage modulates the vertex tint, including fractional edges.
    auto glyph=descriptor(256,32,addr,Format::k_8);
    glyph.swizzle=XE_GPU_MAKE_TEXTURE_SWIZZLE(1,1,1,R);
    glyph.endianness=xe::Endian::k8in32;
    data[addr+3]=0; data[addr+2]=127; data[addr+1]=255;
    assert(cache.prepare(glyph,read,batch,false));
    assert(batch.rgba[0]==0x00ffffff && batch.rgba[1]==0x7fffffff && batch.rgba[2]==0xffffffff);
    assert(cache.prepare(glyph,read,batch,true) && batch.rgba.empty());
    data[addr+2]=128;
    assert(cache.prepare(glyph,read,batch,true) && batch.rgba[1]==0x80ffffff);
    assert(!cache.prepare(glyph,[&](uint32_t a,size_t n){return read(a,n-1);},batch,true));
    glyph.swizzle=XE_GPU_MAKE_TEXTURE_SWIZZLE(R,R,R,1);
    assert(cache.prepare(glyph,read,batch,true) && batch.rgba[1]==0xff808080);
    glyph.swizzle=XE_GPU_MAKE_TEXTURE_SWIZZLE(R,0,0,R);
    assert(cache.prepare(glyph,read,batch,true) && batch.rgba[1]==0x80000080);
    glyph.swizzle=XE_GPU_MAKE_TEXTURE_SWIZZLE(R,G,B,A);
    assert(!cache.prepare(glyph,read,batch,true));
  }
  for (const auto& l:layouts) {
    auto tf=std::bit_cast<Fetch>(std::array<uint32_t,6>{l[0],addr|l[1],l[2],l[3],3,0xa00});
    assert(cache.prepare(tf,read,batch,true));
    assert(batch.width*batch.height==batch.rgba.size() && !batch.rgba.empty());
    assert(cache.prepare(tf,read,batch,true) && batch.rgba.empty());
    auto alt=tf;
    alt.clamp_z=xe::ClampMode::kClampToEdge;
    assert(cache.prepare(alt,read,batch,true) && batch.rgba.empty());
    alt.dword_0^=1u<<10;
    assert(ui::atlasKey(alt).dword_0!=ui::atlasKey(tf).dword_0);
    alt.stacked=1;
    assert(ui::atlasKey(alt).clamp_z==xe::ClampMode::kClampToEdge);
    data[addr]^=1;
    assert(cache.prepare(tf,read,batch,true) && !batch.rgba.empty());
    assert(!cache.prepare(tf,[&](uint32_t a,size_t n){return read(a,n-1);},batch,true));
  }
  std::puts("PASS: nine live menu layouts, 4096-wide BC3, reuse, invalidation and short reads.");
  regs[XE_GPU_REG_PA_SC_WINDOW_SCISSOR_BR]=W|(H<<16);
  regs[XE_GPU_REG_PA_SC_SCREEN_SCISSOR_TL]=33|(44<<16);
  regs[XE_GPU_REG_PA_SC_SCREEN_SCISSOR_BR]=W|(H<<16);
  regs[XE_GPU_REG_PA_CL_VPORT_XSCALE]=std::bit_cast<unsigned>(640.f);
  regs[XE_GPU_REG_PA_CL_VPORT_YSCALE]=std::bit_cast<unsigned>(-360.f);
  regs[XE_GPU_REG_RB_BLENDCONTROL0]=0x07010706;
  regs[XE_GPU_REG_RB_COLOR_MASK]=15;
  auto state=ui::state(regs);
  assert(state && state->raster.writeMask==15);
  regs[XE_GPU_REG_RB_COLOR_MASK]=0;
  assert(ui::state(regs)->raster.writeMask==0);
  // The scrolling briefing map writes a clip shape without writing colour,
  // tests the nesting level, then pops it before drawing the next panel.
  regs[XE_GPU_REG_RB_STENCILREFMASK]=0x000ff301;
  regs[XE_GPU_REG_RB_DEPTHCONTROL]=1|(2<<8)|(3<<14);
  auto clip=ui::state(regs)->raster;
  ui::stencil(regs,clip);
  assert(clip.uiStencil && !clip.writeMask && clip.stencilRef==1 &&
         clip.stencilRead==0xf3 && clip.stencilWrite==15 && clip.stencilPass==3 && clip.stencilFunc==2);
  auto shape=*state;
  shape.raster=clip;
  shape.system[8]=0;
  assert(ui::solidClip(shape));
  shape.system[8]=1;
  shape.system[9]=6;
  assert(!ui::solidClip(shape));
  shape.system[9]=7;
  assert(ui::solidClip(shape));
  shape.raster.writeMask=7;
  assert(!ui::solidClip(shape));
  regs[XE_GPU_REG_RB_DEPTHCONTROL]=1|(2<<8);
  regs[XE_GPU_REG_RB_STENCILREFMASK]=0x0000ff02;
  ui::stencil(regs,clip);
  assert(clip.uiStencil && !clip.stencilWrite && clip.stencilRef==2 && clip.stencilPass==0);
  regs[XE_GPU_REG_RB_DEPTHCONTROL]=1|(2<<8)|(4<<14);
  ui::stencil(regs,clip);
  assert(clip.stencilPass==4);
  regs[XE_GPU_REG_RB_DEPTHCONTROL]=0;
  ui::stencil(regs,clip);
  assert(clip.uiLayer && !clip.uiStencil && !clip.stencilWrite);
  std::puts("PASS: UI stencil push, clipped colour, pop and disabled state.");
  regs[XE_GPU_REG_RB_COLOR_MASK]=7;
  assert(ui::state(regs)->raster.writeMask==7);
  regs[XE_GPU_REG_RB_COLOR_MASK]=15;
  assert(state && state->raster.width==W-33 && state->raster.height==H-44);
  assert(state->raster.blend==RasterOptions::Blend::Straight);
  assert(state->system[0]==1.f && state->system[1]==1.f);
  VertexDeclaration decl{};
  using V=xe::VertexFormat;
  decl.inputs[0]={3,6,0,3,V::k_32_32_32_FLOAT,{0,1,2,5}};
  decl.inputs[1]={3,6,3,2,V::k_32_32_FLOAT,{0,1,4,4}};
  decl.inputs[2]={3,6,5,1,V::k_8_8_8_8,{2,1,0,3}};
  xe::xe_gpu_vertex_fetch_t vf{};
  vf.type=xe::FetchConstantType::kVertex;
  vf.size=8*6; vf.address=addr/4;
  std::memcpy(&regs[XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0+6],&vf,sizeof(vf));
  for (unsigned i=0;i<8;++i) std::memcpy(data.data()+addr+i*24,&i,4);
  regs[XE_GPU_REG_VGT_INDX_OFFSET]=2;
  assert(ui::candidate(regs,P::kTriangleList,6,false,false));
  assert(ui::geometry(regs,decl,read,batch) && batch.vertices[0]==2 && batch.vertices[60]==7);
  {
    const auto expected=batch.vertexConstants;
    batch.vertexConstants.fill(0x1257ab78);
    world::NativeBank caster{};
    assert(ui::geometry(regs,decl,read,batch,false,false,false,false,&caster.source));
    assert(caster.source && batch.vertexConstants[700]==0x1257ab78);
    caster.upload(batch.vertexConstants.data());
    assert(batch.vertexConstants==expected);
  }
  regs[XE_GPU_REG_VGT_INDX_OFFSET]=3;
  assert(!ui::geometry(regs,decl,read,batch));
  regs[XE_GPU_REG_VGT_DRAW_INITIATOR]=(4u<<16)|(2u<<6)|unsigned(P::kQuadList);
  assert(!ui::geometry(regs,decl,read,batch));
  assert(ui::geometry(regs,decl,read,batch,true));
  assert(batch.indices==std::vector<uint16_t>({0,1,2,0,2,3}) && batch.vertices[0]==3);
  regs[XE_GPU_REG_VGT_DRAW_INITIATOR]=(65532u<<16)|(2u<<6)|unsigned(P::kQuadList);
  assert(!ui::geometry(regs,decl,read,batch,true));
  regs[XE_GPU_REG_VGT_DRAW_INITIATOR]=(4u<<16)|(2u<<6)|unsigned(P::kTriangleStrip);
  assert(!ui::geometry(regs,decl,read,batch,true));
  assert(ui::geometry(regs,decl,read,batch,true,false,true));
  assert(batch.indices==std::vector<uint16_t>({0,1,2,3}));
  regs[XE_GPU_REG_VGT_DRAW_INITIATOR]=(2u<<16)|(2u<<6)|unsigned(P::kTriangleStrip);
  assert(!ui::geometry(regs,decl,read,batch,true,false,true));
  for (auto prim:{P::kLineList,P::kLineStrip}) {
    regs[XE_GPU_REG_VGT_DRAW_INITIATOR]=(2u<<16)|(2u<<6)|unsigned(prim);
    assert(!ui::geometry(regs,decl,read,batch,true,true,true));
    assert(ui::geometry(regs,decl,read,batch,true,true,true,true));
    assert(batch.indices==std::vector<uint16_t>({0,1}));
    auto state=world::camera(regs,world::Pass::Beam);
    assert(state && state->raster.lines && state->raster.strip==(prim==P::kLineStrip));
    assert(!state->raster.depthWrite && state->raster.cull==RasterOptions::Cull::None);
    regs[XE_GPU_REG_VGT_DRAW_INITIATOR]=(3u<<16)|(2u<<6)|unsigned(prim);
    assert(ui::geometry(regs,decl,read,batch,true,true,true,true)==(prim==P::kLineStrip));
  }
  regs[XE_GPU_REG_VGT_DRAW_INITIATOR]=(65532u<<16)|unsigned(P::kTriangleList);
  assert(ui::candidate(regs,P::kTriangleList,65532,true,false,true,true));
  regs[XE_GPU_REG_VGT_DRAW_INITIATOR]=(6u<<16)|4u;
  regs[XE_GPU_REG_VGT_DMA_BASE]=addr+512;
  regs[XE_GPU_REG_VGT_DMA_SIZE]=6;
  regs[XE_GPU_REG_VGT_INDX_OFFSET]=0xfffffe;
  uint16_t indices[]={5,6,7,7,6,8};
  std::memcpy(data.data()+addr+512,indices,sizeof(indices));
  assert(ui::candidate(regs,P::kTriangleList,6,true,false));
  assert(ui::geometry(regs,decl,read,batch) && batch.vertices[0]==3 && batch.vertices[36]==6);
  assert(batch.indices[5]==3 && batch.vertices.size()==48);
  {
    world::Declaration packed{};
    packed.count=packed.buffers=1;
    packed.streams[0]={3,6,3,0,0};
    packed.attr[0].format=V::k_32_32_32_FLOAT;
    ui::IndexCache lists;
    auto indexed=[&] {
      return ui::geometry(regs,packed,read,batch,true,false,true,false,nullptr,&lists,&packed.indices);
    };
    for (unsigned i=0;i<32;++i) std::memcpy(data.data()+addr+512+i*sizeof(indices),indices,sizeof(indices));
    regs[XE_GPU_REG_VGT_DMA_SIZE]=192;
    regs[XE_GPU_REG_VGT_DRAW_INITIATOR]=(192u<<16)|4u;
    assert(indexed() && packed.indices && !packed.indices->resident && batch.indices.size()==192);
    assert(packed.indices->lo==5 && packed.indices->hi==8);
    auto vertices=batch.vertices;
    packed.indices->occupied=packed.indices->resident=true;
    assert(indexed() && batch.indices.empty() && batch.vertices==vertices);
    data[addr+512]^=1;
    assert(indexed() && !packed.indices && batch.indices.size()==192 && lists.bypasses==1);
    assert(batch.indices[0]==0 && batch.indices[1]==2);
    data[addr+512]^=1;
    assert(indexed() && packed.indices && packed.indices->resident && batch.indices.empty());
    regs[XE_GPU_REG_VGT_INDX_OFFSET]=0xfffffd;
    assert(indexed() && batch.indices.empty() && batch.vertices!=vertices);
    regs[XE_GPU_REG_VGT_INDX_OFFSET]=0xfffffa;
    assert(!indexed());
    regs[XE_GPU_REG_VGT_INDX_OFFSET]=0xfffffe;
    regs[XE_GPU_REG_VGT_DMA_SIZE]=191;
    assert(!indexed() && !packed.indices);
    const uint16_t strip[]={5,6,7,0xfffe,6,7,8};
    std::memcpy(data.data()+addr+512,strip,sizeof(strip));
    regs[XE_GPU_REG_VGT_DMA_SIZE]=7;
    regs[XE_GPU_REG_VGT_DRAW_INITIATOR]=(7u<<16)|unsigned(P::kTriangleStrip);
    regs[XE_GPU_REG_PA_SU_SC_MODE_CNTL]=1u<<21;
    regs[XE_GPU_REG_VGT_MULTI_PRIM_IB_RESET_INDX]=0xfffe;
    assert(indexed() && !packed.indices);
    assert(batch.indices==std::vector<uint16_t>({0,1,2,0xffff,1,2,3}) && batch.vertices.size()==21);
    assert(world::camera(regs,world::Pass::Tracks)->raster.restart);
    regs[XE_GPU_REG_PA_SU_SC_MODE_CNTL]=0;
    assert(!ui::geometry(regs,packed,read,batch,true,false,true));
    std::puts("PASS: resident index range, signed base changes, partial wrap, short DMA and restart bypass.");
    regs[XE_GPU_REG_VGT_DMA_SIZE]=6;
    regs[XE_GPU_REG_VGT_DRAW_INITIATOR]=(6u<<16)|4u;
    std::memcpy(data.data()+addr+512,indices,sizeof(indices));
  }
  regs[XE_GPU_REG_VGT_INDX_OFFSET]=0xfffffa;
  assert(!ui::geometry(regs,decl,read,batch)); // wraps only some of the six indices
  // Rebase a draw that crosses 0xffff. The raw compact indices wrap to
  // zero, but the difference from the original minimum must remain exact.
  regs[XE_GPU_REG_VGT_INDX_OFFSET]=65529;
  vf.size=65538*6;
  std::memcpy(&regs[XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0+6],&vf,sizeof(vf));
  auto shifted=[&](uint32_t a,size_t n) {
    if (a==addr+65534*24) a=addr;
    return read(a,n);
  };
  assert(ui::geometry(regs,decl,shifted,batch));
  assert(batch.indices==std::vector<uint16_t>({0,1,2,2,1,3}));
  regs[XE_GPU_REG_VGT_INDX_OFFSET]=0xfffffe;
  vf.size=8*6;
  std::memcpy(&regs[XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0+6],&vf,sizeof(vf));
  regs[XE_GPU_REG_VGT_DMA_SIZE]=5;
  assert(!ui::geometry(regs,decl,read,batch));
  std::puts("PASS: Render2D viewport, scissor, alpha, automatic and DMA batches, signed base and bounds.");
  for (auto fmt:{Format::k_DXT1,Format::k_DXT2_3,Format::k_DXT4_5}) {
    auto tf=descriptor(256,128,addr,fmt);
    tf.tiled=1;
    tf.endianness=xe::Endian::k8in16;
    for (unsigned i=0;i<65536;++i) data[addr+i]=uint8_t((i*93)^(i>>7));
    auto decoded=color(tf,read);
    assert(decoded && cache.prepare(tf,read,batch,false,true));
    const unsigned words=fmt==Format::k_DXT1 ? 2 : 4;
    assert(batch.rgba.size()==64*32*words);
    for (unsigned i=0;i<64*32;++i) {
      auto pixels=texture::decompress(fmt,batch.rgba.data()+i*words);
      for (unsigned j=0;j<16;++j)
        assert(pixels[j]==(*decoded)[(i/64*4+j/4)*256+i%64*4+j%4]);
    }
  }
  std::puts("PASS: intact BC1, BC2 and BC3 blocks match the reference decoder.");
  {
    auto compare=[&]<unsigned bytes>(unsigned cols,unsigned rows,unsigned pitch) {
      const unsigned extent=pitch*((rows+31)/32)*32*bytes;
      std::vector<std::byte> source(extent);
      for (unsigned i=0;i<extent;++i) source[i]=std::byte((37*i)^(i>>5)^(i>>14));
      std::vector<uint32_t> actual(cols*rows*(bytes/4));
      unsigned needed=0;
      for (unsigned e=0;e<4;++e) {
        auto order=xe::Endian(e);
        assert(texture::untile<bytes>(source,actual,cols,rows,pitch,order));
        for (unsigned y=0;y<rows;++y) for (unsigned x=0;x<cols;++x) {
          const unsigned offset=texture::util::GetTiledOffset2D(x,y,pitch,std::countr_zero(bytes));
          needed=std::max(needed,offset+bytes);
          for (unsigned w=0;w<bytes/4;++w) {
            uint32_t word;
            std::memcpy(&word,source.data()+offset+4*w,4);
            assert(actual[(y*cols+x)*(bytes/4)+w]==xe::GpuSwap(word,order));
          }
        }
      }
      source.resize(needed);
      assert(texture::untile<bytes>(source,actual,cols,rows,pitch,xe::Endian::kNone));
      source.pop_back();
      assert(!texture::untile<bytes>(source,actual,cols,rows,pitch,xe::Endian::kNone));
    };
    compare.operator()<4>(1280,720,1280);
    compare.operator()<4>(96,65,128);
    compare.operator()<8>(128,64,160);
    compare.operator()<16>(96,33,128);
    std::puts("PASS: exact tiled RGBA and BC words, four endian modes, row padding, partial tiles and truncation.");
  }
  std::array<uint32_t,8> blocks={0x924900ff,0x24924924,0x000007e0,0x01010101,
                                 0x924800ff,0x24924924,0x000007e0,0x01010101};
  auto before=texture::decompress(Format::k_DXT4_5,blocks.data());
  for (auto pixel:before) assert(!(pixel>>24));
  assert(ui::clearPadding(blocks)==1 && !blocks[2] && !blocks[3] && blocks[6]==0x7e0);
  assert(ui::clearPadding(blocks)==0);
  std::puts("PASS: invisible menu padding only, movie repeats, chroma and matrix changes, refresh limit.");
  if (argc<2) return 0;
  {
    world::Declaration mesh;
    mesh.buffers=mesh.count=2;
    mesh.streams[0]={93,4,3,0,0};
    mesh.streams[1]={94,2,2,0,0};
    mesh.attr[0]={0,0,world::Format::k_32_32_32_FLOAT,false,false,{}};
    mesh.attr[1]={1,0,world::Format::k_32_32_FLOAT,false,false,{}};
    world::DirectVertices direct;
    std::vector<uint32_t> reference,scratch{123};
    for (unsigned order=0;order<4;++order) {
      for (unsigned i=0;i<2;++i) {
        auto buf=vf;
        buf.address=addr/4+i*256;
        buf.size=512;
        buf.endian=xe::Endian((order+i)%4);
        std::memcpy(&regs[XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0+2*(93+i)],&buf,sizeof(buf));
      }
      mesh.direct=nullptr;
      assert(mesh.unpackRange(regs,5,31,read,reference,batch.fetch.emplace()));
      mesh.direct=&direct;
      assert(mesh.unpackRange(regs,5,31,read,scratch,batch.fetch.emplace()));
      assert(scratch.size()==1 && scratch[0]==123 && direct.words==reference.size());
      std::vector<uint32_t> uploaded(direct.words);
      direct.upload(uploaded.data());
      assert(uploaded==reference);
      assert(!mesh.unpackRange(regs,5,31,[&](uint32_t a,size_t n){return read(a,n-1);},
                               scratch,batch.fetch.emplace()));
      assert(!direct.words);
    }
    mesh.attr[1].format=world::Format::k_10_11_11;
    assert(mesh.unpackRange(regs,5,31,read,scratch,batch.fetch.emplace()));
    assert(!direct.words && scratch.size()==reference.size());
    std::puts("PASS: direct multistream uploads match packed vertices and preserve normal conversion.");
    world::MeshCache cache;
    mesh.cache=&cache;
    auto sample=[&] {
      assert(mesh.unpackRange(regs,5,31,read,batch.vertices,batch.fetch.emplace()));
      assert(mesh.cached && !direct.words);
      return mesh.cached->packed;
    };
    assert(sample()==scratch && cache.hits==0);
    mesh.cached->gpu=4321;
    mesh.cached->resident=mesh.cached->occupied=true;
    mesh.cached->lastReader=41;
    assert(sample()==scratch && cache.hits==1 && mesh.cached->gpu==4321);
    // Only the second stream changes. A fenced slice is still protected.
    const auto lastByte=addr+1024+4*(5*2+32*2)-1;
    data[lastByte]^=128;
    assert(sample()!=scratch && cache.hits==1 && !mesh.cached->gpu && !mesh.cached->resident);
    assert(!mesh.cached->writable(42,true));
    data[lastByte]^=128;
    assert(sample()==scratch && cache.hits==1);
    mesh.attr[1].stream=0;
    sample();
    assert(cache.hits==1);
    mesh.attr[1].stream=1;
    auto buf=regs.GetVertexFetch(94);
    buf.endian=xe::Endian::k8in32;
    std::memcpy(&regs[XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0+188],&buf,sizeof(buf));
    sample();
    assert(cache.hits==1);
    // Do not publish a partial cache hit when a later stream is missing.
    assert(!mesh.unpackRange(regs,5,31,[&](uint32_t a,size_t n) {
      return read(a,n-(a>=addr+1024));
    },scratch,batch.fetch.emplace()));
    assert(!mesh.cached && !direct.words);
    std::puts("PASS: multistream mesh reuse, independent edits, layout changes and fenced storage.");
  }
  {
    world::MeshCache cache;
    world::Declaration mesh;
    mesh.cache=&cache;
    mesh.buffers=mesh.count=1;
    mesh.streams[0]={95,4,4,0,0};
    mesh.attr[0]={0,1,world::Format::k_10_11_11,true,true,{}};
    auto buffer=vf;
    buffer.address=addr/4;
    buffer.size=2048;
    buffer.endian=xe::Endian::k8in32;
    auto sample=[&] {
      std::memcpy(&regs[XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0+190],&buffer,sizeof(buffer));
      assert(mesh.unpackRange(regs,0,127,read,batch.vertices,batch.fetch.emplace()));
      assert(mesh.cached && mesh.cached->packed.size()==512);
      return mesh.cached->packed;
    };
    const auto first=sample();
    assert(sample()==first && cache.hits==1);
    data[addr+2047]^=1;
    assert(sample()!=first && cache.hits==1);
    data[addr+2047]^=1;
    assert(sample()==first && cache.hits==1);
    buffer.endian=xe::Endian::kNone;
    sample();
    mesh.attr[0].format=world::Format::k_11_11_10;
    sample();
    assert(cache.hits==1);
    assert(!mesh.unpackRange(regs,0,127,[&](uint32_t a,size_t n){return read(a,n-1);},batch.vertices,batch.fetch.emplace()));
    assert(!mesh.cached);
    // Repeated units at addresses with the same old direct-mapped index.
    auto original=buffer.address;
    sample();
    const auto before=cache.hits;
    const auto index=[](uint32_t word){return (word*2654435761u)>>25;};
    unsigned other=original+512;
    while (index(other)!=index(original)) ++other;
    buffer.address=other;
    sample();
    buffer.address=original;
    sample();
    assert(cache.hits==before+1);

    buffer.size=16384;
    std::memcpy(&regs[XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0+190],&buffer,sizeof(buffer));
    auto large=[&] {
      assert(mesh.unpackRange(regs,0,4095,read,batch.vertices,batch.fetch.emplace()));
      assert(mesh.cached && mesh.cached->packed.size()==16384);
    };
    large();
    mesh.cached->gpu=123;
    assert(mesh.cached->offset>=world::MeshCache::smallBytes &&
           mesh.cached->offset+65536<=world::MeshCache::storageBytes);
    assert(mesh.cached->writable(20,true));
    mesh.cached->resident=mesh.cached->occupied=true;
    mesh.cached->lastReader=20;
    assert(!mesh.cached->writable(20,false) && !mesh.cached->writable(21,true));
    assert(mesh.cached->writable(21,false) && mesh.cached->writable(22,true));
    large();
    assert(mesh.cached->resident && mesh.cached->gpu==123 && cache.hits==before+2);
    auto* full=mesh.cached;
    assert(mesh.unpackRange(regs,0,4094,read,batch.vertices,batch.fetch.emplace()));
    assert(mesh.cached!=full && mesh.cached->offset!=full->offset);
    large();
    assert(mesh.cached==full && mesh.cached->gpu==123 && cache.hits==before+3);
    data[addr+65535]^=1;
    large();
    assert(!mesh.cached->gpu && !mesh.cached->resident && !mesh.cached->writable(21,true) && cache.hits==before+3);
    data[addr+65535]^=1;
  }
  regs[XE_GPU_REG_PA_CL_VPORT_ZSCALE]=std::bit_cast<unsigned>(1.f);
  regs[XE_GPU_REG_RB_BLENDCONTROL0]=0x00010001;
  {
    auto saved=regs;
    regs[XE_GPU_REG_RB_DEPTHCONTROL]=0x708767;
    regs[XE_GPU_REG_RB_STENCILREFMASK]=0x00f0ffa2;
    const auto mesh=world::camera(regs,world::Pass::Team);
    assert(mesh && mesh->raster.stencilRef==0xa2 && mesh->raster.stencilWrite==0xf0);
    world::Outlines selection;
    selection.mark(mesh->raster);
    assert(!selection.ready());
    regs[XE_GPU_REG_RB_DEPTHCONTROL]=0x700261;
    regs[XE_GPU_REG_RB_STENCILREFMASK]=0x00fff0a0;
    assert(!selection.color(regs,world::spritePixel));
    assert(selection.color(regs,0x4966a6bd6adf5292ull) && selection.ready());
    assert(selection.palette[0xa0]==0xff00ffffu && selection.palette[0xa7]==0xff00ffffu);
    assert(!selection.palette[0] && !selection.palette[0x20]);
    selection={};
    regs[XE_GPU_REG_RB_STENCILREFMASK]=0x00ffff00;
    assert(selection.color(regs,0x4966a6bd6adf5292ull) && !selection.ready() && !selection.palette[0]);
    regs[XE_GPU_REG_RB_DEPTHCONTROL]=0x708766;
    assert(!world::camera(regs,world::Pass::Infantry)->raster.stencilWrite);
    regs=saved;
  }
  auto worldState=world::camera(regs);
  assert(worldState && !worldState->raster.uiLayer);
  assert(worldState && worldState->raster.depthWrite && worldState->raster.depthFunc==3);
  regs[XE_GPU_REG_RB_DEPTHCONTROL]=0x708766;
  assert(world::camera(regs)->raster.depthFunc==6 && world::camera(regs)->raster.depthWrite);
  regs[XE_GPU_REG_RB_DEPTHCONTROL]=0x708762;
  regs[XE_GPU_REG_RB_BLENDCONTROL0]=0x07060706;
  regs[XE_GPU_REG_PA_SU_SC_MODE_CNTL]=6;
  const auto overlayState=world::camera(regs,world::Pass::Detail);
  assert(overlayState && !overlayState->raster.depthWrite && overlayState->raster.depthFunc==6);
  assert(overlayState->raster.blend==RasterOptions::Blend::Straight && overlayState->raster.clockwise);
  assert(overlayState->raster.cull==RasterOptions::Cull::Back);
  assert(world::material(0xB05A92D369E8BE80ull)->overlay());
  using Blend=RasterOptions::Blend;
  assert(!world::material(bootPixel,ui::render2D));
  assert(!world::material(ui::gammaPixel,ui::render2D));
  for (auto ps:{0x5CB8628928D47D07ull,0xD8F6A1F0FA3793CBull,0xBD4EA2D837F423A3ull,
                0x4A53BB5E79D54007ull,0x4D3EB12066FE2C71ull,0x2D38D49761BDA89Bull}) {
    auto m=world::material(ps);
    assert(m && m->translated() && !m->beam() && m->effect() && m->strips());
  }
  assert(world::material(0x2EE1747267F9623Full)->overlay());
  assert(world::material(0x0F53DF9BFC8FB2D9ull)->overlay());
  assert(world::material(0x89708451F1CE3141ull)->pass==world::Pass::Team);
  assert(world::material(0x79B1EEFD15FD7D54ull)->pass==world::Pass::Flash);
  for (auto ps:{0x46AF263D2218EAF7ull,0x155F139ECD1FF2A4ull,0x1AF859DD4CB21CC1ull,
                0xD2C6E3AB3035ECE2ull,0x648E3B41D7083AF3ull,0x3A537F7F19526043ull}) {
    auto m=world::material(ps);
    assert(m && m->beam() && m->textures==2 && m->effect() && m->strips());
  }
  for (auto ps:{0xC296A22E91A8FA03ull,0x463D0093FBE6DC8Eull,0xFDB04BDA9791E827ull,0x6E30F1CF74416B19ull}) {
    auto m=world::material(ps);
    assert(m && m->beam() && m->textures==3);
  }
  for (auto vs:{0x9C90A5FAA92689DBull,0x8C64C13D175D02B3ull}) {
    assert(world::material(bootPixel,vs)->beam());
    assert(world::material(ui::gammaPixel,vs)->beam());
  }
  assert(!world::material(0xBBF2F9DA10FD0AA1ull));
  std::puts("PASS: laser, lightning and line routing, including shared UI shaders.");
  assert(world::material(world::spritePixel)->pass==world::Pass::Sprite);
  for (uint64_t ps:{uint64_t(bootPixel),uint64_t(world::spritePixel)}) {
    const auto m=world::material(ps,world::tracksVertex);
    assert(m && m->pass==world::Pass::Tracks && m->strips() && m->effect() && m->texture==0);
  }
  const auto water=world::material(world::oceanPixel);
  assert(water && water->water() && water->texture==1 && !water->effect());
  const auto sea=world::camera(regs,water->pass);
  assert(sea && sea->raster.depthWrite && sea->raster.depthFunc==6 && sea->raster.blend==Blend::Straight);
  {
    auto local=regs;
    auto particle=world::material(world::underwaterPixel);
    assert(particle && particle->texture==1 && particle->pass==world::Pass::Distort);
    assert(world::material(world::wakePixel)->pass==world::Pass::Wake);
    assert(!world::camera(local,world::Pass::Wake));
    local[XE_GPU_REG_RB_BLENDCONTROL0]=1;
    assert(world::camera(local,world::Pass::Particle)->raster.blend==Blend::Straight);
    local[XE_GPU_REG_PA_SC_WINDOW_SCISSOR_BR]=512|(512<<16);
    local[XE_GPU_REG_PA_SC_SCREEN_SCISSOR_TL]=0;
    local[XE_GPU_REG_PA_CL_VPORT_XSCALE]=std::bit_cast<unsigned>(256.f);
    local[XE_GPU_REG_PA_CL_VPORT_YSCALE]=std::bit_cast<unsigned>(-256.f);
    const auto wake=world::camera(local,world::Pass::Wake);
    assert(wake && wake->raster.width==256 && !wake->raster.depthWrite && wake->raster.blend==Blend::Additive);
    assert(!world::camera(local,world::Pass::Surface));
    const auto mirror=world::camera(local,world::Pass::Surface,true);
    assert(mirror && mirror->raster.depthWrite && mirror->system[56]==1);
    local[XE_GPU_REG_RB_COLOR_MASK]=0;
    assert(!world::camera(local,world::Pass::Surface,true)->raster.writeMask);
    world::WaterView view;
    world::Bank bank{};
    auto set=[&](unsigned r,unsigned j,float v){bank[4*r+j]=std::bit_cast<uint32_t>(v);};
    auto state=*sea;
    state.system={1,1,-1,0,0,0,1};
    set(28,0,.5f); set(29,1,1); set(31,3,1);
    assert(view.project(bank,state,true) && view.rows[0]==.25f && view.rows[5]==-.5f);
    set(119,0,1); set(120,1,1); set(121,3,1); set(122,2,-1);
    assert(!view.project(bank,state,false));
    set(122,2,1);
    assert(view.project(bank,state,false));
    view.ready=view.seen=true;
    assert(view.supply(bank,90) && world::constant(bank,92,2)==1);
    view.advance(true);
    assert(view.reuse==2 && !view.supply(bank,90));
    view.advance(true);
    assert(!view.ready && !view.reuse);
    world::Visibility fog;
    assert(!fog.projection(bank,state));
    set(11,0,.01f); set(11,1,.02f); set(11,2,10.f); set(11,3,20.f);
    assert(fog.projection(bank,state));
    // World (2,1,4) maps to (.5,.25,.75) after reversed depth.
    auto dot=[&](unsigned n) { auto p=fog.rows.data()+n*4; return p[0]*.5f+p[1]*.25f+p[2]*.75f+p[3]; };
    assert(std::abs(dot(0)/dot(2)-.12f)<1e-5f && std::abs(dot(1)/dot(2)-.42f)<1e-5f);
    set(122,2,0);
    assert(!fog.projection(bank,state));
    auto tf=descriptor(16,16,addr,Format::k_8);
    tf.pitch=1; tf.tiled=0; tf.endianness=xe::Endian::kNone;
    std::vector<uint32_t> pixels;
    std::fill_n(data.begin()+addr,512,0);
    assert(!world::visibilityPixels(tf,read,pixels));
    data[addr+32+5]=192;
    assert(world::visibilityPixels(tf,read,pixels) && pixels[5]==0xc000u);
    std::fill_n(data.begin()+addr,512,255);
    assert(!world::visibilityPixels(tf,read,pixels));
    // Compare the direct Mykonos visibility path against the original
    // full RGBA decode, including padding, both tile parities and BGRA.
    for (unsigned i=0;i<512*512*3;++i) data[addr+i]=uint8_t((i*2654435761u)>>24);
    for (unsigned side:{32u,96u,128u,256u,512u}) for (bool tiled:{false,true})
      for (unsigned order=0;order<4;++order) for (bool bgra:{false,true}) {
        auto fog4=descriptor(side,side,addr,Format::k_4_4_4_4);
        fog4.pitch=tiled ? side/32+(side<128) : (side/128+1)*4;
        fog4.tiled=tiled;
        fog4.endianness=xe::Endian(order);
        fog4.packed_mips=1;
        if (bgra) fog4.swizzle=XE_GPU_MAKE_TEXTURE_SWIZZLE(B,G,R,1);
        const auto full=color(fog4,read);
        if (!full) std::fprintf(stderr,"Reference visibility %u tiled=%d: %s\n",side,tiled,full.error());
        assert(full);
        assert(world::visibilityPixels(fog4,read,pixels));
        const auto* compact=reinterpret_cast<const uint8_t*>(pixels.data());
        for (unsigned i=0;i<side*side;++i) assert(compact[i]==uint8_t((*full)[i]));
        assert(!world::visibilityPixels(fog4,[&](uint32_t a,size_t n){return read(a,n-1);},pixels));
      }
    std::puts("PASS: 80 RGBA4 visibility maps match full decoding, including all endian modes.");
    std::puts("PASS: ocean cameras and retirement, underwater routing, visibility pitch and reversed depth.");
  }
  for (auto control:{0x400u,8u,0x706u}) {
    regs[XE_GPU_REG_RB_BLENDCONTROL0]=control;
    const auto mark=world::camera(regs,world::Pass::Tracks);
    assert(mark && !mark->raster.depthWrite && mark->raster.depthFunc==6 && mark->system[6]>sea->system[6]);
    assert(mark->raster.blend==(control==0x706 ? Blend::Straight : Blend::Multiply));
  }
  std::puts("PASS: ocean and tread depth, shared pixels, strip limits, restart and rebasing.");
  {
    Fetch cube{};
    cube.type=xe::FetchConstantType::kTexture;
    cube.dimension=xe::DataDimension::kCube;
    cube.format=Format::k_16_16_16_16_FLOAT;
    cube.pitch=4; cube.size_2d.width=cube.size_2d.height=127;
    cube.size_2d.stack_depth=5; cube.base_address=addr>>12;
    ui::Atlas env{};
    assert(env.oceanCube(cube,read,batch,false) && batch.rgba.size()==128*128*6*2);
    ui::TextureScan worker;
    assert(worker.start());
    assert(env.oceanCube(cube,read,batch,true,&worker) && batch.rgba.empty());
    const auto last=addr+128*128*6*8-1;
    data[last]^=1;
    assert(env.oceanCube(cube,read,batch,true,&worker) && batch.rgba.size()==128*128*6*2);
    assert(!std::memcmp(batch.rgba.data(),data.data()+addr,128*128*6*8));
    data[last]^=1;
    assert(!env.oceanCube(cube,[&](uint32_t a,size_t n){return read(a,n-1);},batch,true));
    cube.tiled=1;
    cube.endianness=xe::Endian::k8in16;
    for (unsigned face=0;face<6;++face) for (unsigned y=0;y<128;++y) for (unsigned x=0;x<128;++x) {
      unsigned offset=face*128*128*8+texture_util::GetTiledOffset2D(x,y,128,3);
      const uint32_t value=(face<<24)|(y<<8)|x;
      uint32_t words[]={xe::GpuSwap(value,cube.endianness),xe::GpuSwap(~value,cube.endianness)};
      std::memcpy(data.data()+addr+offset,words,8);
    }
    assert(env.oceanCube(cube,read,batch,true) && batch.rgba.size()==128*128*6*2);
    for (unsigned i=0;i<128*128*6;++i) {
      const uint32_t value=((i>>14)<<24)|(((i>>7)&127)<<8)|(i&127);
      assert(batch.rgba[2*i]==value && batch.rgba[2*i+1]==~value);
    }
    assert(env.oceanCube(cube,read,batch,true) && batch.rgba.empty());
    data[addr+6*128*128*8-1]^=1;
    assert(env.oceanCube(cube,read,batch,true) && !batch.rgba.empty());
    cube.size_2d.stack_depth=4;
    assert(!env.oceanCube(cube,read,batch,true));
  }
  for (auto [control,mode]:{std::pair{0x01010101u,Blend::Additive},{0x01060106u,Blend::AlphaAdditive},
                             {0x07060706u,Blend::Straight},{0x07010701u,Blend::Premultiplied}}) {
    regs[XE_GPU_REG_RB_BLENDCONTROL0]=control;
    assert(world::camera(regs)->raster.blend==mode);
    for (auto key:{0x9FDF1AE15A14EDA0ull,0x7D73F19D30D3AADDull,0xD414A046258A1347ull,
                  0xD452CCD1D2A91999ull,0x43EF70E8FE9BD60Aull,0x91CCCE29DE8C7086ull,
                  0x8E772F7FC93B15B6ull,0x1E377F6A4E930920ull}) {
      const auto m=world::material(key);
      assert(m && m->effect() && !m->texture);
      auto fx=world::camera(regs,m->pass);
      assert(fx && !fx->raster.depthWrite && fx->raster.depthFunc==6 && fx->raster.blend==mode);
    }
  }
  assert(!world::camera(regs,world::Pass::Shadow));
  assert(world::material(0x64AEFABEAAF90BFAull)->pass==world::Pass::Infantry);
  assert(world::material(0xCE8C47BAA254DAA1ull)->pass==world::Pass::Team);
  assert(world::material(0x82E78FD6D37E0C68ull)->pass==world::Pass::Team);
  assert(world::material(0xF0726921B600A976ull)->solidShadow());
  assert(!world::material(0x6FBC5E77FC385756ull)->solidShadow());
  for (unsigned bits:{0u,1u,2u,3u,0xfffffffdu}) {
    regs[XE_GPU_REG_SHADER_CONSTANT_BOOL_000_031+4]=bits;
    assert(world::recolor(*world::camera(regs,world::Pass::Infantry))==bool(bits&1));
  }
  world::LightHistory lightCache;
  const auto basePS=regs.Get<reg::SQ_PS_CONST>().base;
  const auto c0=XE_GPU_REG_SHADER_CONSTANT_000_X+4*basePS;
  for (auto pass:{world::Pass::Infantry,world::Pass::Team}) {
    for (unsigned lane=0;lane<4;++lane) regs[c0+lane]=std::bit_cast<uint32_t>(0.25f*lane);
    const auto camera=world::camera(regs,pass);
    assert(camera && camera->system[52]==0.f && camera->system[53]==.25f &&
           camera->system[54]==.5f && camera->system[55]==.75f);
  }
  std::array<uint32_t,1024> bank{};
  lightCache.terrain(bank);
  assert(!lightCache.advance(true));
  unsigned refreshes=0;
  for (unsigned frame=0;frame<60;++frame) {
    if (!lightCache.reuse()) { ++refreshes; lightCache.rendered=true; }
    bank.fill(frame);
    lightCache.terrain(bank);
    lightCache.ground=true;
    for (unsigned i=0;i<bank.size();++i)
      assert(bank[i]==(i>=113*4 && i<117*4 ? frame-frame%3 : frame));
    assert(lightCache.advance(true)==(frame%3!=2));
    assert(!lightCache.ground && !lightCache.rendered);
  }
  assert(refreshes==20);
  lightCache.rendered=true;
  lightCache.terrain(bank);
  assert(!lightCache.advance(true)); // no successful ground draw
  lightCache.ground=lightCache.rendered=true;
  lightCache.terrain(bank);
  assert(lightCache.advance(true));
  lightCache.ground=true;
  assert(!lightCache.advance(false) && !lightCache.reuse()); // mode change / failed presentation
  std::puts("PASS: faction selection, opaque caster routing, 20 light refreshes in 60 frames and camera isolation.");
  regs[XE_GPU_REG_PA_SU_SC_MODE_CNTL]=0;
  std::puts("PASS: color write masks, secondary terrain alpha blend, reversed depth and face culling.");
  assert(world::normal10(0xffffffffu,V::k_10_11_11)==0x3fffffffu);
  assert(world::normal10(0x80000000u|0x400u,V::k_10_11_11)==0x20000200u);
  regs[XE_GPU_REG_PA_SC_WINDOW_SCISSOR_BR]=1024|(1024<<16);
  assert(!world::camera(regs));
  assert(world::material(0x610D2213ECA43CC1ull)->pass==world::Pass::Ground && !world::material(bootPixel));
  regs[XE_GPU_REG_PA_SC_SCREEN_SCISSOR_BR]=0x20002000;
  regs[XE_GPU_REG_PA_CL_VPORT_XSCALE]=std::bit_cast<unsigned>(512.f);
  regs[XE_GPU_REG_PA_CL_VPORT_YSCALE]=std::bit_cast<unsigned>(-512.f);
  regs[XE_GPU_REG_RB_DEPTHCONTROL]=0x700766;
  auto light=world::camera(regs,world::Pass::Shadow);
  assert(light && light->target.width==1024 && light->target.height==1024 &&
         light->system[0]==1.f && light->system[1]==1.f && light->raster.depthWrite &&
         light->raster.depthFunc==6 && light->raster.blend==Blend::Replace);
  std::puts("PASS: eight effect materials, quad expansion, four blend modes and separate light camera.");
  FILE* f=std::fopen(argv[1],"rb");
  assert(f);
  uint64_t key;
  unsigned seen=0,wide=0,grids=0,models=0,terrain=0,effects=0,shadows=0;
  regs[XE_GPU_REG_VGT_DMA_SIZE]=6;
  std::memcpy(data.data()+addr+512,indices,sizeof(indices));
  vf.endian=xe::Endian::k8in32;
  std::memcpy(&regs[XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0+190],&vf,sizeof(vf));
  while (std::fread(&key,8,1,f)) {
    uint32_t n,size;
    assert(std::fread(&n,4,1,f) && std::fread(&size,4,1,f) && n<=4096 && size<=64);
    std::vector<uint32_t> words(n);
    std::vector<uint8_t> map(size);
    assert(std::fread(words.data(),4,n,f)==n && std::fread(map.data(),1,size,f)==size);
    const auto vs=GenericVertex::parse(words);
    assert(vs && vs->key==key && size==2*vs->count);
    uint32_t records;
    assert(std::fread(&records,4,1,f));
    for (unsigned r=0;r<records;++r) {
      auto live=words;
      uint64_t ps;
      uint32_t lengths[2],count;
      assert(std::fread(&ps,8,1,f) && world::material(ps,key));
      assert(std::fread(lengths,4,2,f)==2 && std::fread(&count,4,1,f) && count==vs->count);
      auto order=vs->fetches;
      std::sort(order.begin(),order.begin()+count,[](auto a,auto b){return a.instruction<b.instruction;});
      for (unsigned j=0;j<count;++j) assert(std::fread(&live[3*order[j].instruction],4,3,f)==3);
      auto replay=GenericVertex::parse(live);
      world::Declaration camera;
      assert(replay && replay->key==key && camera.bind(live,*replay,map));
      camera.tileGrid=key==world::tileShader;
      for (unsigned j=0;j<2;++j) {
        auto buffer=vf;
        buffer.address=(j+1)*0x100000/4;
        buffer.size=lengths[j];
        std::memcpy(&regs[XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0+188+2*j],&buffer,sizeof(buffer));
      }
      regs[XE_GPU_REG_VGT_INDX_OFFSET]=0;
      unsigned limit=camera.tileGrid ? 1024 : lengths[1]/camera.streams[0].stride;
      assert(limit>=4 && limit<=65536);
      uint16_t test[]={1,2,3,3,2,uint16_t(limit-1)};
      std::memcpy(data.data()+addr+512,test,sizeof(test));
      assert(ui::geometry(regs,camera,read,batch) && batch.indices[5]==limit-2);
      if (camera.tileGrid) {
        assert(batch.vertices.size()==world::tileWords && batch.vertices.back()==1);
        auto table=batch.vertices;
        assert(!terrain::expand(table,batch.indices)); // last index jumps to another cell
        const uint16_t compact[]={0,1,2,3,4,5};
        assert(terrain::expand(table,compact) && table.size()==6*12);
        table=batch.vertices;
        table.back()=1022;
        assert(!terrain::expand(table,compact));
        table.pop_back();
        assert(!terrain::expand(table,compact));
        assert(!ui::geometry(regs,camera,[&](uint32_t a,size_t n){return read(a,a==0x200000 ? n-4 : n);},batch));
        ++grids;
      } else if (world::material(ps,key)->terrain()) ++terrain;
      else if (world::material(ps,key)->shadow()) ++shadows;
      else if (world::material(ps,key)->effect()) ++effects;
      else ++models;
      regs[XE_GPU_REG_VGT_INDX_OFFSET]=0xfffffe;
      std::memcpy(data.data()+addr+512,indices,sizeof(indices));
      std::memcpy(&regs[XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0+190],&vf,sizeof(vf));
    }
    if (vs->count>world::maxAttributes) continue;
    // Supply a local float4 stream with the disc shader's live write masks.
    for (unsigned j=0;j<vs->count;++j) {
      auto input=vs->fetches[j];
      auto i=3*input.instruction;
      words[i]=0x05f80000u|(input.reg<<12);
      words[i+1]=38u<<16;
      for (unsigned k=0;k<4;++k) words[i+1]|=((input.mask&(1<<k)) ? k : 7)<<(3*k);
      words[i+2]=4;
    }
    auto bound=GenericVertex::parse(words);
    world::Declaration native;
    assert(bound && bound->key==key && native.bind(words,*bound,map));
    if (key==ui::render2D || key==ui::movieVertex) {
      auto input=VertexDeclaration::bind(words,*bound,map,0);
      assert(input && ui::geometry(regs,*input,read,batch));
      assert(batch.vertices.size()==48 && batch.indices[5]==3);
    }
    assert(native.buffers==1 && native.count==vs->count);
    assert(ui::geometry(regs,native,read,batch) && batch.vertices.size()==16 && batch.indices[5]==3);
    uint32_t raw;
    std::memcpy(&raw,data.data()+addr+3*16,4);
    assert(batch.vertices[0]==std::byteswap(raw));
    ++seen;
    if (n>128) ++wide;
  }
  std::fclose(f);
  if (grids+terrain+models)
    std::printf("PASS: camera trace with synthetic indices and data, grids=%u secondary=%u model layouts=%u effects=%u shadows=%u.\n",grids,terrain,models,effects,shadows);
  assert(seen==98 && wide>0);
  std::printf("PASS: %u actual vertex mappings, %u over 128 words, synthetic packed streams and camera selection.\n",seen,wide);
}
