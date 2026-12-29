// Adapter for the partial Switch SDK only. The complete SDK has its own
// XexModule. Accept exactly the same plain memory image as the translator.
#include "ra3_program.h"
#include <cstdio>
#include <rex/hook.h>
#include <rex/system/export_resolver.h>
#include <rex/system/function_dispatcher.h>
#include <rex/system/xex_module.h>
#include <rex/system/xtypes.h>
extern "C" {
#include <switch/crypto/sha256.h>
}

namespace rex::runtime {
namespace program = ra3::program;
namespace {
program::Digest Hash(program::Bytes bytes) {
  program::Digest digest;
  static_assert(digest.size() == SHA256_HASH_SIZE);
  sha256CalculateHash(digest.data(), bytes.data(), bytes.size());
  return digest;
}

bool Fail(const char* why) {
  std::fprintf(stderr, "[RA3 program] %s\n", why);
  std::fflush(stderr);
  return false;
}
}  // namespace

XexModule::XexModule(FunctionDispatcher* dispatcher, system::KernelState* kernel)
    : Module(dispatcher), kernel_state_(kernel) {}
XexModule::~XexModule() { Unload(); }

bool XexModule::Load(std::string_view name, std::string_view path, const void* addr, size_t len) {
  if (loaded_ || !addr || !memory() || !program::matches({static_cast<const uint8_t*>(addr), len}, Hash))
    return Fail("Expected the exact plain EN/ES program used at translation time.");
  auto heap = memory()->LookupHeap(program::base);
  if (!heap || heap->page_size() != 0x10000 ||
      !heap->AllocFixed(program::base, program::image_size, heap->page_size(),
                        memory::kMemoryAllocationReserve | memory::kMemoryAllocationCommit,
                        memory::kMemoryProtectRead | memory::kMemoryProtectWrite))
    return Fail("Failed to allocate program memory at 82000000.");

  base_address_ = program::base;
  loaded_ = true;
  name_ = name;
  path_ = path;
  xex_format_ = kFormatXex2;
  auto file = static_cast<const uint8_t*>(addr);
  xex_header_mem_.assign(file, file + program::header_size);
  auto info = reinterpret_cast<const xex2_security_info*>(
      xex_header_mem_.data() + uint32_t(xex_header()->security_offset));
  security_info_.image_size = info->image_size;
  security_info_.image_flags = info->image_flags;
  security_info_.load_address = info->load_address;
  security_info_.export_table = info->export_table;
  security_info_.page_descriptor_count = info->page_descriptor_count;
  security_info_.page_descriptors = info->page_descriptors;
  auto pe = memory()->TranslateVirtual(base_address_);
  std::memcpy(pe, file + program::header_size, program::image_size);
  pe_time_date_stamp_ = program::le32(pe + 0x108);
  exception_dir_rva_ = program::le32(pe + 0x118 + 120);
  exception_dir_size_ = program::le32(pe + 0x118 + 124);
  program::sections({pe, program::image_size}, [&](const char* section, uint32_t rva,
                                                 uint32_t size, uint32_t flags) {
    binary_sections_.push_back({section, base_address_ + rva, size, pe + rva,
                                bool(flags & 0x20000000), bool(flags & 0x80000000)});
  });
  return true;
}

bool XexModule::LoadContinue() {
  if (!loaded_) return false;
  if (finished_load_) return true;
  auto dispatch = function_dispatcher();
  auto resolver = dispatch->export_resolver();
  if (image_size() != program::image_size || entry_point() != program::entry ||
      !resolver || !dispatch->GetFunction(entry_point()))
    return Fail("Image layout or dispatch entry mismatch.");

  auto pe = memory()->TranslateVirtual(base_address_);
  // Resolve everything before writing any slots, so failure cannot leave
  // a partially bound image or change the records while walking them.
  std::vector<std::pair<uint32_t, uint32_t>> bindings;
  bindings.reserve(304);
  bool ok = program::imports(xex_header_mem_, {pe, program::image_size},
                            [&](const program::Import& imp) {
    uint32_t target = 0;
    if (imp.thunk) {
      if (dispatch->GetFunction(imp.thunk)) target = imp.thunk;
    } else {
      auto exp = resolver->GetExportByOrdinal(imp.library, imp.ordinal);
      if (exp && exp->type == Export::Type::kVariable && exp->is_implemented())
        target = exp->variable_ptr;
    }
    if (!target) {
      std::fprintf(stderr, "[RA3 program] Unresolved %s ordinal %u at %08x\n",
                   imp.library.data(), unsigned(imp.ordinal), imp.slot);
      return false;
    }
    bindings.emplace_back(imp.slot, target);
    return true;
  });
  if (!ok) return Fail("Import binding failed.");
  for (auto [slot, target] : bindings)
    memory::store_and_swap<uint32_t>(pe + (slot - base_address_), target);
  finished_load_ = true;
  std::fprintf(stderr, "[RA3 program] 291 functions, 13 variables. Entry %08x.\n", entry_point());
  std::fflush(stderr);
  return true;
}

bool XexModule::Unload() {
  if (!loaded_) return true;
  if (!memory()->LookupHeap(base_address_)->Release(base_address_)) return false;
  loaded_ = finished_load_ = false;
  base_address_ = exception_dir_rva_ = exception_dir_size_ = pe_time_date_stamp_ = 0;
  security_info_ = {};
  xex_format_ = kFormatUnknown;
  xex_header_mem_.clear();
  binary_sections_.clear();
  return true;
}

bool XexModule::GetOptHeader(const xex2_header* header, xex2_header_keys key, void** out) {
  if (!header || !out) return false;
  auto data = program::field({reinterpret_cast<const uint8_t*>(header), program::header_size}, key);
  if (!data) return false;
  if ((key & 255) == 0) {
    uint32_t value = program::be32(data);
    std::memcpy(out, &value, sizeof(value));
  } else {
    *out = const_cast<uint8_t*>(data);
  }
  return true;
}

bool XexModule::GetOptHeader(xex2_header_keys key, void** out) const {
  return loaded_ && GetOptHeader(xex_header(), key, out);
}

uint32_t XexModule::GetProcAddress(uint16_t ordinal) const {
  return loaded_ ? program::lookup({memory()->TranslateVirtual(base_address_), program::image_size},
                                   ordinal) : 0;
}

// This image exports by ordinal only and does not support title updates.
uint32_t XexModule::GetProcAddress(std::string_view) const { return 0; }
int XexModule::ApplyPatch(XexModule*) {
  Fail("Title updates are unsupported.");
  return -1;
}
bool XexModule::ContainsAddress(uint32_t address) {
  return loaded_ && address - base_address_ < program::image_size;
}
std::span<const BinarySection> XexModule::binary_sections() const { return Module::binary_sections(); }
const BinarySection* XexModule::FindSectionByName(std::string_view name) const {
  return Module::FindSectionByName(name);
}
std::span<const BinarySymbol> XexModule::binary_symbols() const { return Module::binary_symbols(); }

// There is no Xbox console identity on this platform. Do not read arguments,
// produce signatures, claim successful verification or modify output buffers.
static uint32_t SignUnavailable() {
  static const bool reported = Fail("XeKeysConsolePrivateKeySign unsupported.");
  (void)reported;
  return X_STATUS_NOT_SUPPORTED;
}
static uint32_t VerifyUnavailable() {
  static const bool reported = Fail("XeKeysConsoleSignatureVerification unsupported.");
  (void)reported;
  return X_STATUS_NOT_SUPPORTED;
}
REX_EXPORT(__imp__XeKeysConsolePrivateKeySign, SignUnavailable)
REX_EXPORT(__imp__XeKeysConsoleSignatureVerification, VerifyUnavailable)
}  // namespace rex::runtime

// Step 09 only prepares a thread. Record when the dispatcher actually
// reaches the game's entry point and call the unmodified translated function.
REX_EXTERN(__real_xstart);
REX_EXTERN(__wrap_xstart) {
  std::fprintf(stderr, "[RA3 boot] 10 dispatching xstart at 821cb3a8\n");
  std::fflush(stderr);
  __real_xstart(ctx, base);
  std::fprintf(stderr, "[RA3 boot] xstart returned\n");
  std::fflush(stderr);
}
