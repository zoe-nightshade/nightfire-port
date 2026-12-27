#include "data/plugin.h"

#include <algorithm>
#include <cstdio>
#include <map>

#include "core/inflate.h"
#include "platform/os.h"

namespace nf {

namespace {

constexpr size_t kMaxManifest = 64 * 1024;
constexpr uint64_t kMaxPackage = 256ull << 20;
constexpr int kMaxDepth = 3;
constexpr int kMaxFolders = 2000;  // someone may choose their whole home folder

// A relative path inside the plugin.
void check_name(const std::string& name) {
    bool ok = !name.empty() && name.front() != '/' && name.find_first_of("\\:") == std::string::npos;
    for (size_t at = 0; ok && at <= name.size();) {
        const size_t end = std::min(name.find('/', at), name.size());
        const std::string part = name.substr(at, end - at);
        ok = !part.empty() && part != "." && part != "..";
        at = end + 1;
    }
    if (!ok) throw FormatError("the file name \"" + name + "\" is not valid");
}

class FolderFiles : public PluginFiles {
public:
    explicit FolderFiles(std::wstring path) : path_(std::move(path)) {}

    bool has(const std::string& name) const override {
        check_name(name);
        os::FileInfo info;
        return os::file_info(os::join(path_, os::from_utf8(name)), &info) && !info.dir;
    }
    Bytes read(const std::string& name, size_t max_size) const override {
        check_name(name);
        const std::wstring file = os::join(path_, os::from_utf8(name));
        os::FileInfo info;
        if (!os::file_info(file, &info) || info.dir) throw FormatError(name + " is missing");
        if (info.size > max_size) throw FormatError(name + " is too large");
        return read_file(file);
    }

private:
    std::wstring path_;
};

class PackageFiles : public PluginFiles {
public:
    explicit PackageFiles(const std::wstring& path) {
        os::FileInfo info;
        if (!os::file_info(path, &info) || info.size > kMaxPackage) throw FormatError("the package is too large");
        data_ = read_file(path);
        const ByteView d(data_);
        // The end record is 22 bytes, then a comment of up to 64 KiB.
        size_t end = 0;
        bool found = false;
        if (d.size() >= 22) {
            const size_t stop = d.size() - 22 > 0xffff ? d.size() - 22 - 0xffff : 0;
            for (end = d.size() - 22;; --end) {
                if (u32(d, end) == 0x06054b50) {
                    found = true;
                    break;
                }
                if (end == stop) break;
            }
        }
        if (!found) throw FormatError("the package is not a zip file, or its download is incomplete");
        size_t at = u32(d, end + 16);
        for (int left = u16(d, end + 10); left > 0; --left) {
            if (u32(d, at) != 0x02014b50) throw FormatError("the package's list of files is damaged");
            Entry e;
            e.flags = u16(d, at + 8);
            e.method = u16(d, at + 10);
            e.crc = u32(d, at + 16);
            e.packed = u32(d, at + 20);
            e.size = u32(d, at + 24);
            e.offset = u32(d, at + 42);
            const size_t name_size = u16(d, at + 28);
            const ByteView name = sub(d, at + 46, name_size);
            entries_.emplace(std::string(name.begin(), name.end()), e);
            at += 46 + name_size + u16(d, at + 30) + u16(d, at + 32);
        }
        if (entries_.contains("plugin.json")) return;
        // Everything inside one folder, next to what the Finder adds.
        static const std::string kManifest = "/plugin.json";
        for (const auto& [name, e] : entries_) {
            const size_t slash = name.find('/');
            if (slash == std::string::npos || name.compare(slash, std::string::npos, kManifest) != 0) continue;
            if (!top_.empty()) throw FormatError("the package holds more than one plugin");
            top_ = name.substr(0, slash + 1);
        }
    }

    bool has(const std::string& name) const override {
        check_name(name);
        return entries_.contains(top_ + name);
    }
    Bytes read(const std::string& name, size_t max_size) const override {
        check_name(name);
        const auto it = entries_.find(top_ + name);
        if (it == entries_.end()) throw FormatError(name + " is missing");
        const Entry& e = it->second;
        if ((e.flags & 1) != 0) throw FormatError("the package is encrypted");
        if (e.size == 0xffffffff || e.packed == 0xffffffff || e.offset == 0xffffffff) throw FormatError("the package uses zip64");
        if (e.size > max_size) throw FormatError(name + " is too large");
        const ByteView d(data_);
        if (u32(d, e.offset) != 0x04034b50) throw FormatError(name + " is damaged");
        const ByteView packed = sub(d, size_t(e.offset) + 30 + u16(d, size_t(e.offset) + 26) + u16(d, size_t(e.offset) + 28), e.packed);
        Bytes out;
        if (e.method == 0) out.assign(packed.begin(), packed.end());
        else if (e.method == 8) out = inflate_raw(packed, e.size);
        else throw FormatError(name + " uses a compression method that is not supported");
        if (out.size() != e.size || crc32(out) != e.crc) throw FormatError(name + " is damaged");
        return out;
    }

private:
    struct Entry {
        uint16_t flags = 0, method = 0;
        uint32_t crc = 0, packed = 0, size = 0, offset = 0;
    };
    Bytes data_;
    std::map<std::string, Entry> entries_;
    std::string top_;
};

std::string text_member(const JVal& o, const char* key, size_t max_size, bool required) {
    const JVal* v = o.get(key);
    if (v == nullptr && !required) return {};
    if (v == nullptr || v->type != JVal::Str || (required && v->s.empty()) || v->s.size() > max_size) {
        throw FormatError(std::string("plugin.json: \"") + key + "\" must be text of " + (required ? "1 to " : "up to ") +
                          std::to_string(max_size) + " bytes");
    }
    if (std::any_of(v->s.begin(), v->s.end(), [](char c) { return uint8_t(c) < 0x20 || c == 0x7f; })) {
        throw FormatError(std::string("plugin.json: \"") + key + "\" has control characters");
    }
    return v->s;
}

uint32_t parse_version(const std::string& text) {
    uint32_t out = 0;
    size_t at = 0;
    for (int part = 0; part < 3; ++part) {
        uint32_t n = 0;
        size_t digits = 0;
        for (; at < text.size() && text[at] >= '0' && text[at] <= '9' && digits < 4; ++at, ++digits) n = n * 10 + uint32_t(text[at] - '0');
        const bool zeros = digits > 1 && text[at - digits] == '0';
        const bool separator = part == 2 ? at == text.size() : at < text.size() && text[at++] == '.';
        if (digits == 0 || digits > 3 || zeros || !separator) throw FormatError("plugin.json: \"version\" must look like 1.0.0");
        out = out << 10 | n;
    }
    return out;
}

struct Candidate {
    std::wstring path;
    bool package = false;
    bool zip = false;  // .zip: any zip file, not necessarily a plugin
};

std::wstring lower(std::wstring s) {
    for (wchar_t& c : s) {
        if (c >= L'A' && c <= L'Z') c = wchar_t(c + 32);
    }
    return s;
}

void collect(const std::wstring& folder, int depth, int* folders, std::vector<Candidate>* out) {
    if (++*folders > kMaxFolders) return;
    if (os::exists(os::join(folder, L"plugin.json"))) {
        out->push_back({folder});
        return;
    }
    std::vector<os::DirEntry> entries = os::list_dir(folder);
    std::sort(entries.begin(), entries.end(), [](const auto& a, const auto& b) { return a.name < b.name; });
    for (const os::DirEntry& e : entries) {
        if (e.name.empty() || e.name.front() == L'.') continue;
        const std::wstring path = os::join(folder, e.name), name = lower(e.name);
        if (e.dir) {
            if (depth < kMaxDepth && name != L"dist") collect(path, depth + 1, folders, out);
        } else if (name.ends_with(L".nfplugin")) {
            out->push_back({path, true});
        } else if (name.ends_with(L".zip")) {
            out->push_back({path, true, true});
        }
    }
}

}  // namespace

std::shared_ptr<const PluginFiles> open_plugin_folder(const std::wstring& path) { return std::make_shared<FolderFiles>(path); }
std::shared_ptr<const PluginFiles> open_plugin_package(const std::wstring& path) { return std::make_shared<PackageFiles>(path); }

std::string plugin_version_text(uint32_t v) {
    return std::to_string(v >> 20 & 0x3ff) + "." + std::to_string(v >> 10 & 0x3ff) + "." + std::to_string(v & 0x3ff);
}

Plugin parse_plugin_manifest(ByteView json) {
    JVal root;
    std::string error;
    if (!json_parse(std::string(json.begin(), json.end()), root, &error)) throw FormatError("plugin.json: " + error);
    const JVal* format = root.get("format");
    if (format == nullptr || format->type != JVal::Num || format->n < 1) throw FormatError("plugin.json: \"format\" must be 1");
    if (format->n != 1) throw FormatError("it needs a newer version of the game");
    Plugin p;
    p.type = text_member(root, "type", 40, true);
    p.id = text_member(root, "id", 40, true);
    if (p.id.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-") != std::string::npos) {
        throw FormatError("plugin.json: \"id\" can only have the characters a-z, 0-9 and -");
    }
    p.name = text_member(root, "name", 31, true);
    p.version_number = parse_version(text_member(root, "version", 11, true));
    p.version = plugin_version_text(p.version_number);
    p.author = text_member(root, "author", 200, false);
    p.description = text_member(root, "description", 200, false);
    if (const JVal* settings = root.get(p.type.c_str())) p.settings = *settings;
    return p;
}

PluginScan scan_plugins(const std::wstring& folder) {
    PluginScan scan;
    scan.folder = folder;
    if (folder.empty() || !os::is_dir(folder)) return scan;
    std::vector<Candidate> found;
    int folders = 0;
    collect(folder, 0, &folders, &found);
    std::stable_sort(found.begin(), found.end(), [](const Candidate& a, const Candidate& b) { return a.package < b.package; });
    for (const Candidate& c : found) {
        try {
            auto files = c.package ? open_plugin_package(c.path) : open_plugin_folder(c.path);
            if (c.zip && !files->has("plugin.json")) continue;
            Plugin p = parse_plugin_manifest(files->read("plugin.json", kMaxManifest));
            p.path = c.path;
            p.files = std::move(files);
            if (p.type != kPluginTypeMap && p.type != kPluginTypeWeaponSet && p.type != kPluginTypeModifier) {
                throw FormatError(p.name + ": this version of the game does not know the plugin type \"" + p.type + "\"");
            }
            const auto same = std::find_if(scan.plugins.begin(), scan.plugins.end(), [&](const Plugin& q) { return q.id == p.id; });
            if (same != scan.plugins.end()) {
                throw FormatError("another copy of " + same->name + " (" + same->version + ") is used instead");
            }
            scan.plugins.push_back(std::move(p));
        } catch (const std::exception& e) {
            scan.problems.push_back({c.path, e.what()});
        }
    }
    std::stable_sort(scan.plugins.begin(), scan.plugins.end(), [](const Plugin& a, const Plugin& b) { return a.name < b.name; });
    return scan;
}

std::wstring default_plugins_folder() {
    const std::wstring dir = os::user_files_dir(L"Nightfire PC");
    return dir.empty() ? dir : dir + L"plugins";
}

}  // namespace nf
