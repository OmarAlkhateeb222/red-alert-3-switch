// Independent presentation test. No SDK, title data, game saves or SD writes.
#include <switch.h>
#include <cstdint>
#include <array>
#include "ra3_overlay.h"
#include "presentation.h"
#if defined(RA3_PIPELINE_TEST)
#include "pipeline_switch.h"
#elif defined(RA3_TEXTURE_TEST)
#include "texture_switch.h"
#endif

namespace {
using namespace ra3::overlay;
using ra3::gpu::Presentation;
constexpr uint32_t W = 1280, H = 720;
#ifdef RA3_TEXTURE_TEST
std::string detail;
#endif

uint16_t xinput(uint64_t b) {
  uint16_t out = 0;
  for (auto [key,bit] : {std::pair{HidNpadButton_Plus,Start}, {HidNpadButton_Minus,Back},
       {HidNpadButton_A,A}, {HidNpadButton_B,B}, {HidNpadButton_L,LB}, {HidNpadButton_R,RB},
       {HidNpadButton_Up,Up}, {HidNpadButton_Down,Down}, {HidNpadButton_Left,Left}, {HidNpadButton_Right,Right}})
    if (b & key) out |= bit;
  return out;
}

int run() {
  dk::UniqueDevice device = dk::DeviceMaker{}.create();
  if (!device) return 1;
  Presentation present;
  if (!present.init(device,W,H,"romfs:/shaders/")) return 2;
  dk::ImageLayout layout;
  dk::ImageLayoutMaker(device).setDimensions(W,H).setFormat(DkImageFormat_RGBA8_Unorm)
      .setFlags(DkImageFlags_UsageRender | DkImageFlags_UsagePresent).initialize(layout);
  const uint32_t stride = (layout.getSize() + layout.getAlignment()-1) & ~(layout.getAlignment()-1);
  dk::UniqueMemBlock mem = dk::MemBlockMaker(device, Presentation::aligned(stride*2))
      .setFlags(DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image).create();
  if (!mem) return 3;
  std::array<dk::Image,2> outputs;
  for (unsigned i = 0; i < 2; ++i) outputs[i].initialize(layout,mem,stride*i);
  const DkImage* ptrs[] = {&outputs[0], &outputs[1]};
  dk::UniqueSwapchain chain = dk::SwapchainMaker(device,nwindowGetDefault(),ptrs,2).create();
  if (!chain) return 4;

#ifdef RA3_TEXTURE_TEST
  fixture::TextureCheck check;
  const auto& frame = check.target;
#else
  // Reference image with thin diagonals for comparing the FXAA pass.
  dk::ImageLayoutMaker(device).setDimensions(W,H).setFormat(DkImageFormat_RGBA8_Unorm)
      .setFlags(DkImageFlags_PitchLinear).setPitchStride(W*4).initialize(layout);
  dk::UniqueMemBlock data = dk::MemBlockMaker(device, Presentation::aligned(layout.getSize())).create();
  if (!data) return 5;
  dk::Image frame;
  frame.initialize(layout,data,0);
  auto* buf = static_cast<uint32_t*>(data.getCpuAddr());
  for (uint32_t y = 0; y < H; ++y) for (uint32_t x = 0; x < W; ++x) {
    const bool line = (x*5+y*7)%397 < 9;
    const uint32_t grad = (x*24/W + y*14/H);
    buf[y*W+x] = line ? 0xff92804c : 0xff24170c + grad * 0x010101;
  }
#endif
  dk::UniqueMemBlock commands = dk::MemBlockMaker(device, 65536).create();
  dk::UniqueCmdBuf cmd = dk::CmdBufMaker(device).create();
  dk::UniqueQueue queue = dk::QueueMaker(device).create();
  if (!commands || !cmd || !queue) return 6;
#ifdef RA3_TEXTURE_TEST
  if (const int code = check.run(device,cmd,commands,queue)) {
    detail = check.failure;
    return code;
  }
#endif
  PadState pad{};
  padConfigureInput(1, HidNpadStyleSet_NpadStandard);
  padInitializeDefault(&pad);
  Show();
  while (appletMainLoop()) {
    padUpdate(&pad);
    uint64_t b = padGetButtons(&pad);
    if ((b & (HidNpadButton_ZL | HidNpadButton_ZR)) == (HidNpadButton_ZL | HidNpadButton_ZR)) break;
    auto stick = padGetStickPos(&pad, 0);
    Input(xinput(b), stick.x, stick.y, armTicksToNs(armGetSystemTick())/1000000);
    // Keep this diagnostic serial so no command or descriptor slot can be overwritten in flight.
    queue.waitIdle();
    int index = queue.acquireImage(chain);
    if (index < 0 || index > 1) return 7;
    cmd.clear();
    cmd.addMemory(commands, 0, commands.getSize());
    present.draw(cmd, index, frame, outputs[index]);
    queue.submitCommands(cmd.finishList());
    queue.presentImage(chain, index);
  }
  queue.waitIdle();
  return 0;
}
}  // namespace

int main() {
  int status = 8;
  if (R_SUCCEEDED(romfsInit())) {
    status = Init({}, {}, nullptr) ? run() : 9;
    Shutdown();
    romfsExit();
  }
  if (status) {
    ErrorApplicationConfig error{};
#if defined(RA3_PIPELINE_TEST)
    const std::string msg = "RA3 Pipeline Test " RA3_TEST_VERSION " failed at stage " + std::to_string(status) + ". " + detail;
#elif defined(RA3_XENOS_TEST)
    const std::string msg = "RA3 Draw Test " RA3_TEST_VERSION " failed at stage " + std::to_string(status) + ". " + detail;
#elif defined(RA3_TEXTURE_TEST)
    const std::string msg = "RA3 Texture Test " RA3_TEST_VERSION " failed at stage " + std::to_string(status) + ". " + detail;
#else
    const std::string msg = "RA3 display test failed at stage " + std::to_string(status);
#endif
    // The stage number is a diagnostic, not a Horizon result code.
    if (R_FAILED(errorApplicationCreate(&error, msg.c_str(), nullptr))) return 1;
    if (R_FAILED(errorApplicationShow(&error))) return 1;
  }
  return 0;
}
