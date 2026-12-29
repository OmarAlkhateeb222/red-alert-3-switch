// Test the exact plain image and all metadata and addresses consumed on Switch.
#include "ra3_program.h"
#include <cassert>
#include <fstream>
#include <iostream>
#include <set>
#include <vector>
#include <openssl/sha.h>

using namespace ra3::program;

int main(int argc, char** argv) {
  assert(argc == 2);
  std::ifstream src(argv[1], std::ios::binary | std::ios::ate);
  assert(src && src.tellg() == header_size + image_size);
  std::vector<uint8_t> data(header_size + image_size);
  assert(src.seekg(0).read(reinterpret_cast<char*>(data.data()), data.size()));
  auto hash = [](Bytes b) {
    Digest result;
    assert(SHA256(b.data(), b.size(), result.data()));
    return result;
  };
  assert(matches(data, hash));
  assert(!matches(Bytes(data).first(data.size() - 1), hash));
  for (unsigned p : {8u, 0xa8u, 0xb6cu, header_size + 1024, unsigned(data.size() - 1)}) {
    data[p] ^= 1;
    assert(!matches(data, hash));
    data[p] ^= 1;
  }
  Bytes head = Bytes(data).first(header_size), pe = Bytes(data).subspan(header_size);
  assert(be32(field(head, 0x10100)) == entry && be32(field(head, 0x10201)) == base);
  assert(be32(field(head, 0x20200)) == 0x100000);
  assert(be32(field(head, 0x40006) + 12) == 0x45410860);
  assert(field(head, 0x20104) == head.data() + 0xb5c);
  assert(!field(head, 0xffffffff) && !field(head.first(23), 0x10100));
  auto info = head.data() + be32(head.data() + 16);
  assert(be32(info + 4) == image_size && be32(info + 0x110) == base);
  assert(be32(info + 0x160) == base + exports_rva);
  unsigned pages = 0;
  for (unsigned i = 0; i < be32(info + 0x180); ++i)
    pages += be32(info + 0x184 + 24 * i) >> 4;
  assert(pages * 65536 == image_size);
  assert(le32(pe.data() + 0x118 + 120) == 0x16c800 && le32(pe.data() + 0x118 + 124) == 0x41e50);
  sections(pe, [&](const char* name, uint32_t rva, uint32_t size, uint32_t flags) {
    assert(rva + size <= image_size);
    std::cout << "section " << name << ' ' << rva << ' ' << size << ' ' << flags << '\n';
  });
  std::set<uint32_t> slots, functions;
  assert(imports(head, pe, [&](const Import& imp) {
    assert(slots.insert(imp.slot).second);
    if (imp.thunk) assert(functions.insert(imp.thunk).second);
    std::cout << "import " << imp.library << ' ' << imp.ordinal << ' ' << imp.thunk << '\n';
    return true;
  }));
  assert(slots.size() == 304 && functions.size() == 291);
  assert(!imports(head, pe, [](const Import&) { return false; }));
  assert(!imports(head, pe.first(30), [](const Import&) { return true; }));
  assert(!lookup(pe, 0) && !lookup(pe, export_count + 1));
  auto table = pe.data() + exports_rva;
  assert(be32(table + 32) == (base >> 16) && be32(table + 36) == export_count && be32(table + 40) == 1);
  for (unsigned i = 1; i <= export_count; ++i) {
    uint32_t pc = lookup(pe, i);
    assert(pc >= base + 0x1b0000 && pc < base + exports_rva && pc % 4 == 0);
    std::cout << "export " << pc << '\n';
  }
}
