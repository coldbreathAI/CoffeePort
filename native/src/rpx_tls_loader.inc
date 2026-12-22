// Read the linked Cafe ELF data records at startup. The generated PowerPC
// functions already refer to the index by address. No code patching is needed.
namespace cafe_tls {
constexpr uint32_t section_tls = 0x04000000;
struct Loader {
    struct Range { uint32_t address = 0, bytes = 0; bool tls = false; };
    std::vector<Range> sections;
    uint32_t low = UINT32_MAX, high = 0, alignment = 16;
    uint32_t budget = 64u << 20;
    explicit Loader(size_t count) : sections(count) {}

    bool record(size_t index, uint32_t address, uint32_t bytes, uint32_t type,
                uint32_t flags, uint32_t align) {
        const bool tls = flags & section_tls;
        if (type != 1 && type != 8) return !tls;
        if (flags & 4) return !tls;
        sections[index] = {address, bytes, tls};
        if (!tls) return true;
        if (align > 0x10000 || (align & (align - 1))) return false;
        alignment = std::max(alignment, align);
        low = std::min(low, address);
        high = std::max(high, address + bytes);
        return high - low <= (16u << 20);
    }

    // Both RELA and SYMTAB may be zlib-packed. Charge the expanded size
    // before allocating, including every referenced symbol table.
    bool table(const std::vector<uint8_t>& file, const uint8_t* sh,
               uint32_t stride, std::vector<uint8_t>& out) {
        const auto start = be32(sh + 16), size = be32(sh + 20), entry = be32(sh + 36);
        if (!size || uint64_t(start) + size > file.size() || (entry && entry != stride)) return false;
        const auto* src = file.data() + start;
        const bool packed = be32(sh + 8) & 0x08000000;
        if (packed && size < 4) return false;
        const auto count = packed ? be32(src) : size;
        if (!count || count > budget || count % stride) return false;
        budget -= count;
        if (!packed) {
            out.assign(src, src + count);
            return true;
        }
        out.resize(count);
        uLongf n = count;
        return uncompress(out.data(), &n, src + 4, size - 4) == Z_OK && n == count;
    }

    bool finish(const std::vector<uint8_t>& file, uint32_t shoff) {
        if (!high) return true;
        if (alignment > 0x10000) return false;
        auto header = [&](size_t i) { return file.data() + shoff + i * 40; };
        std::unordered_map<uint32_t, std::vector<uint8_t>> symbols;
        std::vector<std::pair<uint32_t,uint32_t>> words;
        for (size_t i = 0; i < sections.size(); ++i) {
            const auto* sh = header(i);
            if (be32(sh + 4) != 4 || !be32(sh + 20)) continue;
            const auto link = be32(sh + 24), info = be32(sh + 28);
            if (info >= sections.size()) return false;
            const auto& target = sections[info];
            // Only writable-by-loader, allocated data. Do not patch host
            // functions, debug data, text, imports or addresses outside it.
            if (!target.bytes) continue;
            std::vector<uint8_t> relas;
            if (!table(file, sh, 12, relas)) return false;
            for (size_t p = 0; p < relas.size(); p += 12) {
                const auto* r = relas.data() + p;
                const auto kind = r[7];
                if (kind != 68 && kind != 78) continue; // R_PPC_DTPMOD32 / R_PPC_DTPREL32
                const auto address = be32(r), ordinal = be32(r + 4) >> 8;
                if ((address & 3) || address < target.address ||
                    uint64_t(address) + 4 > uint64_t(target.address) + target.bytes ||
                    link >= sections.size() || be32(header(link) + 4) != 2 || !ordinal) return false;
                auto& table_bytes = symbols[link];
                if (table_bytes.empty() && !table(file, header(link), 16, table_bytes)) return false;
                if (ordinal >= table_bytes.size() / 16) return false;
                const auto* symbol = table_bytes.data() + ordinal * 16;
                const auto section = be16(symbol + 14);
                if ((symbol[12] & 15) != 6 || section >= sections.size() ||
                    !sections[section].tls || words.size() >= 65536) return false; // local STT_TLS only
                uint32_t value = main_module;
                if (kind == 78) {
                    // Cafe STT_TLS values are offsets into the TLS image.
                    const int64_t offset = int64_t(be32(symbol + 4)) + int32_t(be32(r + 8));
                    if (offset < 0 || offset >= high - low) return false;
                    value = uint32_t(offset);
                }
                words.emplace_back(address, value);
            }
        }
        std::sort(words.begin(), words.end());
        for (size_t i = 1; i < words.size(); ++i)
            if (words[i-1].first == words[i].first) return false;
        Template next;
        next.alignment = alignment;
        next.bytes.resize(high - low);
        for (const auto& [address, value] : words) st32(address, value);
        for (const auto& s : sections) if (s.tls)
            std::memcpy(next.bytes.data() + (s.address - low), mem::ptr(s.address), s.bytes);
        image = std::move(next);
        return true;
    }
};
}
