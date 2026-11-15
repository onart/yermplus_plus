#include "yr_json.h"

#include <new>

#include "../../externals/nlohmann_json/json.hpp"

namespace yr {

    namespace {
        using J = nlohmann::ordered_json;

        /// JSON 문법 오류의 자리만 찾는 SAX. DOM 해석은 오류 자리를 돌려주지 않아서, 실패했고 자리를 원할 때만 이것으로 한 번 더 읽습니다.
        struct ErrorPosition {
            size_t position = 0;
            bool null() { return true; }
            bool boolean(bool) { return true; }
            bool number_integer(J::number_integer_t) { return true; }
            bool number_unsigned(J::number_unsigned_t) { return true; }
            bool number_float(J::number_float_t, const J::string_t&) { return true; }
            bool string(J::string_t&) { return true; }
            bool binary(J::binary_t&) { return true; }
            bool start_object(size_t) { return true; }
            bool key(J::string_t&) { return true; }
            bool end_object() { return true; }
            bool start_array(size_t) { return true; }
            bool end_array() { return true; }
            bool parse_error(size_t p, const std::string&, const nlohmann::detail::exception&) {
                position = p;
                return false;
            }
        };
    }

    static_assert(sizeof(J) == sizeof(Json), "Json::storage_ 크기를 nlohmann 값과 맞추십시오");
    static_assert(alignof(J) <= 8, "Json::storage_ 정렬이 모자랍니다");

#define YR_JSON_SELF (*std::launder(reinterpret_cast<J*>(storage_)))
#define YR_JSON_CSELF (*std::launder(reinterpret_cast<const J*>(storage_)))
#define YR_JSON_OTHER(o) (*std::launder(reinterpret_cast<const J*>((o).storage_)))

    Json::Json() { new (storage_) J(); }
    Json::Json(std::nullptr_t) { new (storage_) J(nullptr); }
    Json::Json(bool v) { new (storage_) J(v); }
    Json::Json(int v) { new (storage_) J(v); }
    Json::Json(unsigned int v) { new (storage_) J(v); }
    Json::Json(long v) { new (storage_) J(v); }
    Json::Json(unsigned long v) { new (storage_) J(v); }
    Json::Json(long long v) { new (storage_) J(v); }
    Json::Json(unsigned long long v) { new (storage_) J(v); }
    Json::Json(float v) { new (storage_) J(v); }
    Json::Json(double v) { new (storage_) J(v); }
    Json::Json(const char* v) { new (storage_) J(v); }
    Json::Json(const char* p, size_t n) { new (storage_) J(std::string(p, n)); }

    Json::Json(std::initializer_list<Json> init) {
        bool isObject = true;
        for (const Json& e : init) {
            const J& r = YR_JSON_OTHER(e);
            if (!r.is_array() || r.size() != 2 || !r[0].is_string()) {
                isObject = false;
                break;
            }
        }
        if (isObject) {
            J* self = new (storage_) J(J::value_t::object);
            for (const Json& e : init) {
                const J& r = YR_JSON_OTHER(e);
                (*self)[r[0].get_ref<const std::string&>()] = r[1];
            }
        }
        else {
            J* self = new (storage_) J(J::value_t::array);
            for (const Json& e : init) { self->push_back(YR_JSON_OTHER(e)); }
        }
    }

    Json::Json(const Json& o) { new (storage_) J(YR_JSON_OTHER(o)); }
    Json::Json(Json&& o) noexcept { new (storage_) J(std::move(*std::launder(reinterpret_cast<J*>(o.storage_)))); }
    Json& Json::operator=(const Json& o) {
        if (this != &o) { YR_JSON_SELF = YR_JSON_OTHER(o); }
        return *this;
    }
    Json& Json::operator=(Json&& o) noexcept {
        if (this != &o) { YR_JSON_SELF = std::move(*std::launder(reinterpret_cast<J*>(o.storage_))); }
        return *this;
    }
    Json::~Json() { YR_JSON_SELF.~J(); }

    Json Json::object() {
        Json j;
        *std::launder(reinterpret_cast<J*>(j.storage_)) = J::object();
        return j;
    }
    Json Json::array() {
        Json j;
        *std::launder(reinterpret_cast<J*>(j.storage_)) = J::array();
        return j;
    }
    Json Json::array(std::initializer_list<Json> init) {
        Json j;
        J& r = *std::launder(reinterpret_cast<J*>(j.storage_));
        r = J::array();
        for (const Json& e : init) { r.push_back(YR_JSON_OTHER(e)); }
        return j;
    }

    Json Json::parse(const char* text, size_t size, bool comments, size_t* errorOffset) {
        Json j;
        J& r = *std::launder(reinterpret_cast<J*>(j.storage_));
        r = J::parse(text, text + size, nullptr, false, comments);
        if (errorOffset) { *errorOffset = 0; }
        if (r.is_discarded() && errorOffset) {
            ErrorPosition sax;
            J::sax_parse(text, text + size, &sax, nlohmann::detail::input_format_t::json, true, comments);
            *errorOffset = sax.position;
        }
        return j;
    }

    String Json::dump(int indent) const {
        const std::string s = YR_JSON_CSELF.dump(indent, ' ', false, J::error_handler_t::replace);
        return String(s.data(), s.size());
    }

    bool Json::isNull() const { return YR_JSON_CSELF.is_null(); }
    bool Json::isObject() const { return YR_JSON_CSELF.is_object(); }
    bool Json::isArray() const { return YR_JSON_CSELF.is_array(); }
    bool Json::isString() const { return YR_JSON_CSELF.is_string(); }
    bool Json::isBool() const { return YR_JSON_CSELF.is_boolean(); }
    bool Json::isNumber() const { return YR_JSON_CSELF.is_number(); }
    bool Json::isInteger() const { return YR_JSON_CSELF.is_number_integer(); }
    bool Json::isUnsigned() const { return YR_JSON_CSELF.is_number_unsigned(); }
    bool Json::isFloat() const { return YR_JSON_CSELF.is_number_float(); }
    bool Json::isDiscarded() const { return YR_JSON_CSELF.is_discarded(); }

    bool Json::asBool() const { return YR_JSON_CSELF.get<bool>(); }
    int64_t Json::asInt64() const { return YR_JSON_CSELF.get<int64_t>(); }
    uint64_t Json::asUint64() const { return YR_JSON_CSELF.get<uint64_t>(); }
    double Json::asDouble() const { return YR_JSON_CSELF.get<double>(); }
    float Json::asFloat() const { return YR_JSON_CSELF.get<float>(); }
    const char* Json::asString(size_t* length) const {
        const std::string& s = YR_JSON_CSELF.get_ref<const std::string&>();
        if (length) { *length = s.size(); }
        return s.c_str();
    }

    size_t Json::size() const { return YR_JSON_CSELF.size(); }
    bool Json::empty() const { return YR_JSON_CSELF.empty(); }

    Json& Json::at(size_t i) {
        J& self = YR_JSON_SELF;
        if (self.is_object()) { return reinterpret_cast<Json&>((self.get_ref<J::object_t&>().begin() + ptrdiff_t(i))->second); }
        return reinterpret_cast<Json&>(self.get_ref<J::array_t&>()[i]);
    }
    const Json& Json::at(size_t i) const {
        const J& self = YR_JSON_CSELF;
        if (self.is_object()) { return reinterpret_cast<const Json&>((self.get_ref<const J::object_t&>().begin() + ptrdiff_t(i))->second); }
        return reinterpret_cast<const Json&>(self.get_ref<const J::array_t&>()[i]);
    }
    const char* Json::keyAt(size_t i) const { return (YR_JSON_CSELF.get_ref<const J::object_t&>().begin() + ptrdiff_t(i))->first.c_str(); }

    const Json* Json::find(const char* key) const {
        const J& self = YR_JSON_CSELF;
        if (!self.is_object()) { return nullptr; }
        for (const auto& kv : self.get_ref<const J::object_t&>()) {
            if (kv.first == key) { return &reinterpret_cast<const Json&>(kv.second); }
        }
        return nullptr;
    }
    Json* Json::find(const char* key) {
        J& self = YR_JSON_SELF;
        if (!self.is_object()) { return nullptr; }
        for (auto& kv : self.get_ref<J::object_t&>()) {
            if (kv.first == key) { return &reinterpret_cast<Json&>(kv.second); }
        }
        return nullptr;
    }
    bool Json::contains(const char* key) const { return find(key) != nullptr; }

    Json& Json::operator[](const char* key) {
        J& self = YR_JSON_SELF;
        if (self.is_null()) { self = J::object(); }
        J::object_t& obj = self.get_ref<J::object_t&>();
        for (auto& kv : obj) {
            if (kv.first == key) { return reinterpret_cast<Json&>(kv.second); }
        }
        return reinterpret_cast<Json&>(obj.emplace(std::string(key), J()).first->second);
    }

    const Json& Json::operator[](const char* key) const {
        static const Json none;
        const Json* v = find(key);
        return v ? *v : none;
    }

    bool Json::erase(const char* key) {
        J& self = YR_JSON_SELF;
        if (!self.is_object()) { return false; }
        J::object_t& obj = self.get_ref<J::object_t&>();
        for (auto it = obj.begin(); it != obj.end(); ++it) {
            if (it->first == key) {
                obj.erase(it);
                return true;
            }
        }
        return false;
    }

    void Json::update(const Json& o) { YR_JSON_SELF.update(YR_JSON_OTHER(o)); }

    bool Json::value(const char* key, bool def) const {
        const Json* v = find(key);
        return v && v->isBool() ? v->asBool() : def;
    }
    int Json::value(const char* key, int def) const {
        const Json* v = find(key);
        return v && v->isNumber() ? YR_JSON_OTHER(*v).get<int>() : def;
    }
    int64_t Json::value(const char* key, int64_t def) const {
        const Json* v = find(key);
        return v && v->isNumber() ? v->asInt64() : def;
    }
    uint64_t Json::value(const char* key, uint64_t def) const {
        const Json* v = find(key);
        return v && v->isNumber() ? v->asUint64() : def;
    }
    float Json::value(const char* key, float def) const {
        const Json* v = find(key);
        return v && v->isNumber() ? v->asFloat() : def;
    }
    double Json::value(const char* key, double def) const {
        const Json* v = find(key);
        return v && v->isNumber() ? v->asDouble() : def;
    }
    const char* Json::value(const char* key, const char* def) const {
        const Json* v = find(key);
        return v && v->isString() ? v->asString() : def;
    }

    void Json::pushBack(const Json& v) { YR_JSON_SELF.push_back(YR_JSON_OTHER(v)); }
    void Json::pushBack(Json&& v) { YR_JSON_SELF.push_back(std::move(*std::launder(reinterpret_cast<J*>(v.storage_)))); }

    bool Json::operator==(const Json& o) const { return YR_JSON_CSELF == YR_JSON_OTHER(o); }

#undef YR_JSON_SELF
#undef YR_JSON_CSELF
#undef YR_JSON_OTHER

}
