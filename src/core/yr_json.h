#ifndef YR_JSON_H_
#define YR_JSON_H_

// JSON 값(spec-24 SD-J). 안은 nlohmann::ordered_json(칸 순서 보존)이고 yr_json.cpp 하나만 json.hpp 를 넣습니다 — json.hpp 는 넣기만 해도
// TU 당 16만 줄이라, 쓰는 TU 마다 다시 읽지 않게 겉면만 둡니다. 메서드는 모두 cpp 에 있습니다(장 파일·툴 요청 쪽이라 호출 비용은 상관없음).
//
// 꼴: Json 은 nlohmann 값 16 바이트를 그 자리에 둡니다(OStringStream 과 같은 꼴, 크기는 cpp 의 static_assert). 자식(배열 원소·객체 칸 값)은
// 같은 배치이므로 복사 없이 Json& 로 돌려줍니다. 객체는 순서 보존판이라 차례 접근(size·at·keyAt)이 O(1)입니다 — 반복자 대신 차례 고리로 돕니다.
// 종류가 맞지 않는 읽기(asString 을 수에 등)는 nlohmann 처럼 중단합니다(예외 없음) — 읽기 전에 is* 로 가립니다.
// 글은 const char* 로 주고받습니다(키 포함). asString()·keyAt() 끼리 == 는 포인터 비교이니 글 비교는 std::strcmp 등으로 하십시오.
//
// 중괄호 초기화는 nlohmann 와 같은 규칙입니다: 원소가 모두 [글자, 값] 두 칸이면 객체, 아니면 배열. Json{ { "a", 1 }, { "b", "x" } } 는 객체.

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <string>   // dump 만(String 단계에서 바꿈)

namespace yr {

    class Json {
    public:
        /// null.
        Json();
        Json(std::nullptr_t);
        Json(bool v);
        Json(int v);
        Json(unsigned int v);
        Json(long v);
        Json(unsigned long v);
        Json(long long v);
        Json(unsigned long long v);
        Json(float v);
        Json(double v);
        /// 널 종료 글.
        Json(const char* v);
        /// 길이 있는 글(널이 섞여도 됨).
        Json(const char* p, size_t n);
        /// 중괄호 초기화(위 규칙: 모두 [글자, 값] 쌍이면 객체, 아니면 배열).
        Json(std::initializer_list<Json> init);
        Json(const Json& o);
        Json(Json&& o) noexcept;
        Json& operator=(const Json& o);
        Json& operator=(Json&& o) noexcept;
        ~Json();

        /// 빈 객체·빈 배열.
        static Json object();
        static Json array();
        /// 원소들로 된 배열(쌍이어도 객체로 바꾸지 않음).
        static Json array(std::initializer_list<Json> init);

        /// text 를 읽습니다. 틀리면 isDiscarded() 인 값을 돌려주고, errorOffset 이 있으면 틀린 자리(바이트)를 적습니다.
        /// comments = true 면 // · /* */ 주석을 건너뜁니다.
        static Json parse(const char* text, size_t size, bool comments = false, size_t* errorOffset = nullptr);
        /// 한 줄(indent < 0) 또는 indent 칸 들여쓴 글. 틀린 UTF-8 은 U+FFFD 로 바꿉니다.
        std::string dump(int indent = -1) const;

        bool isNull() const;
        bool isObject() const;
        bool isArray() const;
        bool isString() const;
        bool isBool() const;
        /// 정수·부호 없는 정수·실수 모두.
        bool isNumber() const;
        /// 정수(부호 없는 것 포함 — nlohmann is_number_integer 와 같음).
        bool isInteger() const;
        /// 부호 없는 정수(음수가 아닌 정수 글자는 이 종류로 읽힘).
        bool isUnsigned() const;
        bool isFloat() const;
        /// parse 가 실패한 값.
        bool isDiscarded() const;

        bool asBool() const;
        int64_t asInt64() const;
        uint64_t asUint64() const;
        /// 정수여도 됩니다(바꿔 줌).
        double asDouble() const;
        float asFloat() const;
        /// 글(널 종료, 이 값이 살아 있는 동안 유효). JSON 글에는 \u0000 이 들 수 있어 길이가 필요하면 length 로 받습니다.
        const char* asString(size_t* length = nullptr) const;

        /// 객체 칸 수·배열 원소 수(그 밖은 null 0, 나머지 1 — nlohmann size 와 같음).
        size_t size() const;
        bool empty() const;
        /// i 번째 배열 원소 또는 i 번째 객체 칸 값(칸 순서).
        Json& at(size_t i);
        const Json& at(size_t i) const;
        /// i 번째 객체 칸 이름.
        const char* keyAt(size_t i) const;

        /// 객체 칸. 없으면 nullptr(객체가 아니어도 nullptr).
        const Json* find(const char* key) const;
        Json* find(const char* key);
        bool contains(const char* key) const;
        /// 객체 칸(없으면 null 로 만듦). null 이면 객체가 됩니다.
        Json& operator[](const char* key);
        /// 객체 칸(없거나 객체가 아니면 null 값 하나 — 공용, 읽기만).
        const Json& operator[](const char* key) const;
        /// 차례 접근은 at(i) 로(j[0] 이 널 포인터 → const char* 키로 조용히 넘어가지 않게 막음).
        Json& operator[](int) = delete;
        Json& operator[](size_t) = delete;
        const Json& operator[](int) const = delete;
        const Json& operator[](size_t) const = delete;
        /// 객체 칸을 뺍니다. 있었으면 true.
        bool erase(const char* key);
        /// o(객체)의 칸들을 넣거나 덮습니다(nlohmann update).
        void update(const Json& o);

        /// 객체 칸 값이 그 종류면 그것, 아니면(없거나 종류가 다르면) def.
        bool value(const char* key, bool def) const;
        int value(const char* key, int def) const;
        int64_t value(const char* key, int64_t def) const;
        uint64_t value(const char* key, uint64_t def) const;
        float value(const char* key, float def) const;
        double value(const char* key, double def) const;
        /// 글 칸(이 값 안의 글이거나 def).
        const char* value(const char* key, const char* def) const;

        /// 배열 끝에 더합니다. null 이면 배열이 됩니다.
        void pushBack(const Json& v);
        void pushBack(Json&& v);

        bool operator==(const Json& o) const;
        bool operator!=(const Json& o) const { return !(*this == o); }

    private:
        /// nlohmann::ordered_json 자리(yr_json.cpp 가 그 안에 만듦, 크기는 거기서 static_assert).
        alignas(8) unsigned char storage_[16];
    };

}

#endif
