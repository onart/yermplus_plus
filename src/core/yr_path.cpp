#include "yr_path.h"

#include "yr_array.h"

namespace yr {

    Path::Path(const char* z) : Path(StringView(z)) {}

    Path::Path(StringView v) : text_(v) {
        // '\' 도 구분자(모든 플랫폼) — 간직은 '/' 로.
        for (char& c : text_) {
            if (c == '\\') { c = '/'; }
        }
    }

    StringView Path::rootName() const noexcept {
        const StringView t = view();
        if (t.size() >= 2 && t[1] == ':' && ((t[0] >= 'A' && t[0] <= 'Z') || (t[0] >= 'a' && t[0] <= 'z'))) { return t.substr(0, 2); }
        return StringView();
    }

    StringView Path::rootDirectory() const noexcept {
        const StringView t = view();
        const size_t at = rootName().size();
        if (at < t.size() && t[at] == '/') { return t.substr(at, 1); }
        return StringView();
    }

    StringView Path::rootPath() const noexcept { return view().substr(0, rootName().size() + rootDirectory().size()); }

    StringView Path::relativePart() const noexcept { return view().substr(rootName().size() + rootDirectory().size()); }

    Path::Iterator& Path::Iterator::operator++() noexcept {
        if (cut_ >= rest_.size()) {
            done_ = true;
            rest_ = StringView();
            cut_ = 0;
            return *this;
        }
        rest_ = rest_.substr(cut_ + 1);
        const size_t slash = rest_.find('/');
        cut_ = slash == StringView::NPOS ? rest_.size() : slash;
        return *this;
    }

    Path::Iterator Path::begin() const noexcept {
        Iterator it;
        const StringView rel = relativePart();
        if (rel.empty()) { return it; }
        it.done_ = false;
        it.rest_ = rel;
        const size_t slash = rel.find('/');
        it.cut_ = slash == StringView::NPOS ? rel.size() : slash;
        return it;
    }

    size_t Path::componentCount() const noexcept {
        const StringView rel = relativePart();
        if (rel.empty()) { return 0; }
        size_t n = 1;
        for (char c : rel) {
            if (c == '/') { ++n; }
        }
        return n;
    }

    Path Path::parent() const {
        const StringView root = rootPath();
        const StringView rel = relativePart();
        if (rel.empty()) { return clone(); }
        size_t cut = rel.rfind('/');
        if (cut == StringView::NPOS) { return Path(root); }
        while (cut > 0 && rel[cut - 1] == '/') { --cut; }
        return Path(view().substr(0, root.size() + cut));
    }

    StringView Path::fileName() const noexcept {
        const StringView rel = relativePart();
        const size_t slash = rel.rfind('/');
        return slash == StringView::NPOS ? rel : rel.substr(slash + 1);
    }

    StringView Path::stem() const noexcept {
        const StringView name = fileName();
        if (name == "." || name == "..") { return name; }
        const size_t dot = name.rfind('.');
        if (dot == StringView::NPOS || dot == 0) { return name; }
        return name.substr(0, dot);
    }

    StringView Path::extension() const noexcept {
        const StringView name = fileName();
        if (name == "." || name == "..") { return StringView(); }
        const size_t dot = name.rfind('.');
        if (dot == StringView::NPOS || dot == 0) { return StringView(); }
        return name.substr(dot);
    }

    Path Path::join(StringView rhs) const {
        Path r(rhs);
        if (r.hasRootName() || r.hasRootDirectory()) { return r; }
        if (empty()) { return r; }
        Path out = clone();
        const bool driveOnly = hasRootName() && !hasRootDirectory() && relativePart().empty();
        if (out.text_.back() != '/' && !driveOnly) { out.text_.pushBack('/'); }
        out.text_.append(r.view());
        return out;
    }

    Path& Path::operator/=(StringView rhs) {
        *this = join(rhs);
        return *this;
    }

    Path Path::normalized() const {
        Array<StringView> kept;
        const bool rooted = hasRootDirectory();
        for (StringView c : *this) {
            if (c.empty() || c == ".") { continue; }
            if (c == "..") {
                if (!kept.empty() && kept.back() != "..") { kept.popBack(); }
                else if (!rooted) { kept.pushBack(c); }
                continue;
            }
            kept.pushBack(c);
        }
        String out(rootPath());
        for (size_t i = 0; i < kept.size(); ++i) {
            if (i > 0) { out.pushBack('/'); }
            out.append(kept[i]);
        }
        Path p;
        p.text_ = static_cast<String&&>(out);
        return p;
    }

    bool Path::isPrefixOf(const Path& o) const noexcept {
        if (rootName() != o.rootName() || rootDirectory() != o.rootDirectory()) { return false; }
        Iterator b = o.begin();
        const Iterator e = o.end();
        for (StringView c : *this) {
            if (b == e || *b != c) { return false; }
            ++b;
        }
        return true;
    }

    int Path::compare(const Path& o) const noexcept {
        if (const int c = rootName().compare(o.rootName()); c != 0) { return c; }
        if (const int c = rootDirectory().compare(o.rootDirectory()); c != 0) { return c; }
        Iterator a = begin();
        Iterator b = o.begin();
        const Iterator e;
        for (;;) {
            if (a == e) { return b == e ? 0 : -1; }
            if (b == e) { return 1; }
            if (const int c = (*a).compare(*b); c != 0) { return c; }
            ++a;
            ++b;
        }
    }

}
