#include "deko3d_backend.h"
#include <rex/graphics/graphics_system.h>
#include <switch.h>
#include <string_view>

namespace rex::graphics {
// ReXGlue handles the ring, interrupts, MMIO and vblank. deko3D owns the
// native window directly, so there is no Vulkan provider or ImGui presenter.
class DekoGraphics final : public GraphicsSystem {
  ra3::gpu::IndexedShaders shaders;
  std::vector<ra3::gpu::ProgramPair> names;
  bool mounted=false;

  void CreateProvider(bool) override {}
  std::unique_ptr<CommandProcessor> CreateCommandProcessor() override {
    return std::make_unique<ra3::gpu::DekoIndexedProcessor>(this,kernel_state_,
                                                           std::move(shaders),std::move(names));
  }

 public:
  ~DekoGraphics() override { Shutdown(); }
  std::string name() const override { return "deko3d"; }
  bool has_presentation() const override { return mounted; }

  X_STATUS SetupPresentation(ui::WindowedAppContext* context) override {
    if (mounted) return X_STATUS_SUCCESS;
    if (R_FAILED(romfsInit())) return X_STATUS_UNSUCCESSFUL;
    if (!ra3::gpu::readCatalog("romfs:/shaders/indexed.bin",shaders,names) ||
        !ra3::gpu::programsAvailable("romfs:/shaders/",names)) {
      std::fprintf(stderr,"deko3d: missing or invalid shader catalog or program\n");
      romfsExit();
      return X_STATUS_UNSUCCESSFUL;
    }
    app_context_=context;
    mounted=true;
    return X_STATUS_SUCCESS;
  }
  X_STATUS SetupGuestGpu(runtime::FunctionDispatcher* dispatcher,system::KernelState* kernel) override {
    if (!dispatcher || !kernel || command_processor_ || !mounted || names.empty()) return X_STATUS_UNSUCCESSFUL;
    return GraphicsSystem::SetupGuestGpu(dispatcher,kernel);
  }
  void Shutdown() override {
    GraphicsSystem::Shutdown();
    if (mounted) romfsExit();
    mounted=false;
    app_context_=nullptr;
  }
};
}  // namespace rex::graphics

extern "C" rex::system::IGraphicsSystem* rex_gpu_extra_backend(const char* name) {
  if (!name || std::string_view(name)!="deko3d") return nullptr;
  return new rex::graphics::DekoGraphics();
}
