#include "yr_settings.h"
#include "yr_storage.h"
#include "../core/yr_algorithm.h"
#include "../core/yr_log.h"

#include <cstdint>
#include <cstring>

// 앱 설정 저장소(spec-55 ST2). 값은 Json 객체 하나(순서 보존판)에 두고, 쓸 때 키 차례로 정렬한 새 객체를 만들어 덤프합니다.

namespace yr {

    Settings::Settings(const char* name) : values_(Json::object()) {
        bool good = name && name[0];
        for (const char* p = name; good && *p; ++p) { good = *p != '/' && *p != '\\'; }
        if (!good) {
            LOGWITH("[settings] bad name, using \"settings\"");
            name = "settings";
        }
        const String& folder = storageFolder(StorageKind::SETTINGS);
        if (!folder.empty()) {
            path_ = folder + name + ".json";
            Array<uint8_t> bytes;
            if (readFile(path_.cStr(), &bytes)) {
                Json j = Json::parse(reinterpret_cast<const char*>(bytes.data()), bytes.size());
                if (!j.isDiscarded() && j.isObject()) {
                    values_ = std::move(j);
                }
                else {
                    // 깨진 파일: 비운 채 시작하고 원래 바이트는 .bad 로(다음 저장이 덮지 않게 먼저 옮김)
                    const String bad = path_ + ".bad";
                    badFile_ = true;
                    if (writeFileAtomic(bad.cStr(), bytes.data(), bytes.size())) { removeFile(path_.cStr()); }
                    LOGWITH("[settings] broken file moved to", bad.cStr());
                }
            }
        }
        else {
            LOGWITH("[settings] no settings folder — values stay in memory");
        }
        detail::addStorageSaver(this, [](void* who) { static_cast<Settings*>(who)->save(); });
    }

    Settings::~Settings() {
        detail::removeStorageSaver(this);
        save();
    }

    int64_t Settings::getInt(const char* key, int64_t def) const {
        LockGuard g(lock_);
        const Json* v = values_.find(key);
        if (!v || !v->isInteger()) { return def; }
        if (v->isUnsigned() && v->asUint64() > uint64_t(INT64_MAX)) { return def; }
        return v->asInt64();
    }

    double Settings::getDouble(const char* key, double def) const {
        LockGuard g(lock_);
        const Json* v = values_.find(key);
        return v && v->isNumber() ? v->asDouble() : def;
    }

    bool Settings::getBool(const char* key, bool def) const {
        LockGuard g(lock_);
        const Json* v = values_.find(key);
        return v && v->isBool() ? v->asBool() : def;
    }

    String Settings::getString(const char* key, const char* def) const {
        LockGuard g(lock_);
        const Json* v = values_.find(key);
        if (!v || !v->isString()) { return String(def ? def : ""); }
        size_t n = 0;
        const char* s = v->asString(&n);
        return String(s, n);
    }

    Array<String> Settings::getStringList(const char* key) const {
        LockGuard g(lock_);
        Array<String> out;
        const Json* v = values_.find(key);
        if (!v || !v->isArray()) { return out; }
        out.reserve(v->size());
        for (size_t i = 0; i < v->size(); ++i) {
            const Json& e = v->at(i);
            if (!e.isString()) { return Array<String>(); }
            size_t n = 0;
            const char* s = e.asString(&n);
            out.pushBack(String(s, n));
        }
        return out;
    }

    void Settings::setInt(const char* key, int64_t v) {
        Json nv(static_cast<long long>(v));
        LockGuard g(lock_);
        Json& slot = values_[key];
        if (slot != nv || !slot.isInteger()) {
            slot = std::move(nv);
            dirty_ = true;
        }
    }

    void Settings::setDouble(const char* key, double v) {
        Json nv(v);
        LockGuard g(lock_);
        Json& slot = values_[key];
        // nlohmann 의 == 는 1 과 1.0 을 같다고 보므로 꼴도 봄(정수로 남은 칸을 실수로 바꾸는 것은 바뀜)
        if (slot != nv || !slot.isFloat()) {
            slot = std::move(nv);
            dirty_ = true;
        }
    }

    void Settings::setBool(const char* key, bool v) {
        Json nv(v);
        LockGuard g(lock_);
        Json& slot = values_[key];
        if (slot != nv) {
            slot = std::move(nv);
            dirty_ = true;
        }
    }

    void Settings::setString(const char* key, StringView v) {
        Json nv(v.data(), v.size());
        LockGuard g(lock_);
        Json& slot = values_[key];
        if (slot != nv) {
            slot = std::move(nv);
            dirty_ = true;
        }
    }

    void Settings::setStringList(const char* key, const Array<String>& v) {
        Json nv = Json::array();
        for (const String& s : v) { nv.pushBack(Json(s.data(), s.size())); }
        LockGuard g(lock_);
        Json& slot = values_[key];
        if (slot != nv) {
            slot = std::move(nv);
            dirty_ = true;
        }
    }

    bool Settings::has(const char* key) const {
        LockGuard g(lock_);
        return values_.contains(key);
    }

    bool Settings::remove(const char* key) {
        LockGuard g(lock_);
        if (!values_.erase(key)) { return false; }
        dirty_ = true;
        return true;
    }

    bool Settings::dirty() const {
        LockGuard g(lock_);
        return dirty_;
    }

    bool Settings::save() {
        LockGuard serial(saveLock_);   // save 끼리 차례로 — 먼저 만든 바이트가 나중 것을 덮지 않게
        String text;
        {
            LockGuard g(lock_);
            if (!dirty_) { return true; }
            if (path_.empty()) { return false; }
            // 키 차례(바이트 비교)로 정렬한 새 객체 — 같은 내용이면 같은 바이트
            Array<size_t> order(values_.size());
            for (size_t i = 0; i < order.size(); ++i) { order[i] = i; }
            sort(order.begin(), order.end(), [this](size_t a, size_t b) { return std::strcmp(values_.keyAt(a), values_.keyAt(b)) < 0; });
            Json sorted = Json::object();
            for (size_t i : order) { sorted[values_.keyAt(i)] = values_.at(i); }
            text = sorted.dump(2);
            text += '\n';
            dirty_ = false;
        }
        if (writeFileAtomic(path_.cStr(), text.data(), text.size())) {
            flushStorage();   // web: pagehide 뒤 비동기 내리기가 끝난다는 보장이 없어 save 마다 바로 내림
            return true;
        }
        LockGuard g(lock_);
        dirty_ = true;   // 다음 save 에 다시
        LOGWITH("[settings] write failed:", path_.cStr());
        return false;
    }
}
