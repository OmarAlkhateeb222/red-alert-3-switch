#include "ra3_overlay.h"
#include "shader_addresses.h"
#include <cassert>
#include <cstdio>
#include <png.h>
#include <set>

using namespace ra3::overlay;

namespace {
void checkShaderAddresses() {
  struct Program {
    std::array<uint32_t, 16> words{};
    const auto& ucode_data() const { return words; }
  } shader;
  ra3::gpu::ShaderAddresses<Program> table;
  static_assert(sizeof(table) <= 128 * 1024);
  for (uint32_t i = 0; i < 1000000; ++i) {
    const uint32_t address = i * 64;
    assert(!table.lookup(address, shader.words));
    table.remember(address, shader);
    assert(table.lookup(address, shader.words) == &shader);
  }
  table.remember(0, shader);
  auto changed = shader.words;
  changed[5] = 42;
  assert(!table.lookup(0, changed));
  assert(!table.lookup(0, std::span(changed).first(4)));
  table.clear();
  assert(!table.lookup(0, shader.words));
  ra3::gpu::ShaderBindings<Program> bindings;
  bool hit=false;
  // Change a fetch outside the sampled words. All five inputs deliberately
  // land in one set, including two separate copies of the same program.
  for (unsigned i=0;i<4;++i) {
    changed[5]=i;
    auto& e=bindings.probe(changed,hit);
    assert(!hit);
    e.key=i+10;
    e.shader=&shader;
    e.native.assign(16,i);
  }
  auto& original=bindings.probe(shader.words,hit);
  assert(hit && original.key==10 && original.shader==&shader && original.native[5]==0);
  changed[5]=4;
  bindings.probe(changed,hit);
  assert(!hit);
  assert(&bindings.probe(shader.words,hit)==&original && hit);
  changed[5]=1;
  bindings.probe(changed,hit);
  assert(!hit && bindings.hits==2 && bindings.misses==6);
  bindings.probe(std::span(changed).first(4),hit);
  assert(!hit);
  std::puts("PASS: moving program buffers, patched fetches, length changes and colliding shader bindings.");
  std::puts("PASS: one million changing shader addresses, bytecode reuse and cache reset.");
}

uint64_t ms = 0;
int saved = 0;
Settings last;
void save(const Settings& s) {
  assert(!IsOpen());  // also checks that the commit callback can query the menu
  last = s;
  ++saved;
}
int send(uint16_t b, int elapsed = 16) {
  ms += elapsed;
  return Input(b, 0, 0, ms);
}
void tap(uint16_t b) { assert(send(b)); assert(send(0)); }
void shot(const char* name, int w, int h) {
  int changed;
  const auto* data = ra3_menu_picture(w,h,&changed);
  assert(data && changed);
  assert(ra3_menu_picture(w,h,&changed) == data && !changed);
  assert(!data[0] && !data[w*h-1]);
  std::set<uint32_t> palette;
  for (int i = 0; i < w*h; ++i) {
    const unsigned rgba = data[i], a = rgba >> 24;
    for (int c = 0; c < 24; c+=8) assert(((rgba >> c)&255) <= a);
    if (rgba) palette.insert(rgba);
  }
  assert(palette.size() > 100);
  // Composite over a flat reference background for the visual check.
  std::vector<uint32_t> pix(data,data+w*h);
  for (auto& v : pix) {
    const uint32_t bg = 255 - (v >> 24);
    v = 0xff000000 | ((v & 0xffffff) + ((bg*21/255)<<16) + ((bg*14/255)<<8) + (bg*9/255));
  }
  png_image png{};
  png.version = PNG_IMAGE_VERSION;
  png.width = w; png.height = h; png.format = PNG_FORMAT_RGBA;
  assert(png_image_write_to_file(&png,name,0,pix.data(),0,nullptr));
  png_image_free(&png);
}
}

int main(int argc, char** argv) {
  assert(argc == 2);
  checkShaderAddresses();
  assert(!Init({}, {}, nullptr, "missing-font-xyz"));
  Show();
  assert(!IsOpen() && !send(Start|Back));
  const std::vector<ra3::LanguageData> data{
    {ra3::FindLanguage("english"), ra3::DataState::kReady, {}, {}, nullptr},
    {ra3::FindLanguage("german"), ra3::DataState::kIncomplete, {}, {}, nullptr},
    {ra3::FindLanguage("spanish"), ra3::DataState::kReady, {}, {}, nullptr}
  };
  assert(Init({}, data, save, argv[1]));
  assert(ra3_setting_short_shaders() && !ra3_setting_swap_resolves());
  assert(!IsOpen() && !send(Start));
  int changed = 9;
  assert(!ra3_menu_picture(1280,720,&changed) && !changed);
  assert(send(Start|Back) && send(Start|Back,499) && !IsOpen());
  assert(send(Start|Back,1) && IsOpen());
  assert(send(Start|Back,750) && IsOpen());
  assert(send(0));
  assert(!ra3_menu_picture(-1,540,nullptr) && !ra3_menu_picture(1921,1080,nullptr));
  shot("out/overlay-en.png",1280,720);
  shot("out/overlay-540.png",960,540);
  assert(!ra3_setting_handheld_540p() && !ra3_setting_1080p() && !ra3_setting_fxaa());
  tap(A);
  assert(ra3_setting_handheld_540p());
  Input(0,0,-27000,ms+=20);
  Input(0,0,-27000,ms+=20);
  send(0);
  tap(Right);
  assert(ra3_setting_1080p());
  tap(Down); tap(Left);
  assert(ra3_setting_fxaa());
  tap(RB);
  for (int i=1; i<=6; i++) {
    tap(Right);
    assert(ra3::g_menu_language == i%6);
    shot(("out/overlay-" + std::to_string(i) + ".png").c_str(), 960,540);
  }
  tap(Down); tap(Right);  // skip incomplete German data
  tap(RB); tap(A); tap(Down); tap(A);
  assert(!ra3_setting_short_shaders() && ra3_setting_swap_resolves());
  tap(Down); tap(Down);
  assert(CurrentScene()==SceneView::All);
  tap(Left); assert(CurrentScene()==SceneView::FullShadows);
  tap(Left); assert(CurrentScene()==SceneView::NoFoliage);
  tap(Right); assert(CurrentScene()==SceneView::FullShadows);
  tap(Right); tap(A); assert(CurrentScene()==SceneView::NoShadows);
  tap(Right); assert(CurrentScene()==SceneView::NoEffects);
  tap(Right); assert(CurrentScene()==SceneView::NoGroundDepth);
  tap(Right); assert(CurrentScene()==SceneView::NoDetails);
  tap(Right); assert(CurrentScene()==SceneView::ModelsOnly);
  tap(Right); assert(CurrentScene()==SceneView::GroundOnly);
  tap(RB); tap(A); tap(Down); tap(A);
  uint16_t b = A|Y|Up|LB;
  int16_t sticks[] = {1,-2,3,-4};
  Remap(&b,nullptr,nullptr,sticks);
  assert(b==(B|X|Up|LB) && sticks[0]==3 && sticks[1]==-4 && sticks[2]==1 && sticks[3]==-2);
  shot("out/overlay-bindings.png",1920,1080);
  assert(send(B) && !IsOpen() && saved==1 && last.gameLanguage=="spanish");
  assert(send(B) && send(0) && !send(0) && !ra3_menu_picture(1280,720,&changed));
  // The Xbox campaign uses the left bumper plus D-pad for ally orders.
  // The settings overlay must release those chords after it closes.
  for (auto direction:{Up,Down,Left,Right}) {
    uint16_t chord=LB|direction;
    int16_t neutral[4]{};
    assert(!send(chord) && !send(0));
    Remap(&chord,nullptr,nullptr,neutral);
    assert(chord==(LB|direction));
  }
  assert(Init(last,data,save,argv[1]));
  assert(!ra3_setting_short_shaders() && ra3_setting_swap_resolves());
  assert(CurrentScene()==SceneView::All);
  assert(ra3_setting_handheld_540p() && ra3_setting_1080p() && ra3_setting_fxaa());
  Show(); tap(LB); tap(Down); tap(Down); tap(A);
  uint16_t original = b;
  Remap(&b,nullptr,nullptr,sticks);
  assert(b==original && sticks[0]==3);
  assert(send(Start|Back) && send(Start|Back,500) && !IsOpen() && saved==2);
  assert(send(0));
  assert(send(Start|Back) && send(Start|Back,500) && IsOpen());
  Shutdown();
  std::puts("PASS: input, held chord, release, remap, settings, languages, redraw, 540p/720p/1080p, RGBA.");
}
