#include "hb_shelf.h"

#include "../../src/platform/yr_storage.h"

#include <cstring>
#include <filesystem>
#include <system_error>

namespace yr::hb {
    namespace fs = std::filesystem;

    bool StyleShelf::refresh() {
        list.clear();
        const String& data = storageFolder(StorageKind::DATA);
        if (data.empty()) { return false; }
        folder = data + "styles/";
        std::error_code ec;
        const fs::path root = fs::u8path(folder.cStr());
        fs::create_directories(root, ec);
        if (!fs::is_directory(root, ec)) { return false; }
        for (fs::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
            if (!it->is_regular_file(ec) || it->path().extension() != ".yrhair") { continue; }
            String name(it->path().stem().generic_u8string().c_str());
            size_t at = list.size();
            list.pushBack(String());
            for (; at > 0 && std::strcmp(name.cStr(), list[at - 1].cStr()) < 0; --at) { list[at] = std::move(list[at - 1]); }
            list[at] = std::move(name);
        }
        return !ec;
    }

    bool StyleShelf::has(StringView name) const {
        for (const String& n : list) { if (n.view() == name) { return true; } }
        return false;
    }

    bool StyleShelf::isName(StringView name) {
        if (name.size() == 0 || name.size() > 120) { return false; }
        for (size_t i = 0; i < name.size(); ++i) {
            const unsigned char c = static_cast<unsigned char>(name.data()[i]);
            if (c < 0x20 || c == 0x7F || std::strchr("\\/:*?\"<>|", c)) { return false; }
        }
        const char first = name.data()[0], last = name.data()[name.size() - 1];
        return first != ' ' && first != '.' && last != ' ' && last != '.';
    }
}
