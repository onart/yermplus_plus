// 생성 파일(tools/yr_scripting --api, spec-51 JR4) — 고치지 말고 다시 생성하십시오(안내는 tools/yr_scripting/yr_scripting_api.h).
// 엔진 모듈 math: 해석 단위가 부를 수 있는 타입·칸·함수와 연결 함수.
#include "../yr_script_api.h"
#include "../../core/yr_type_id.h"
#include "../../math/yr_math.h"

namespace yr {
    constexpr ::yr::ScriptThunk YRSA_0 = ::yr::scriptapi::Thunk<static_cast<float (*)(float)>(&::yr::sin)>::get();
    constexpr ::yr::ScriptThunk YRSA_1 = ::yr::scriptapi::Thunk<static_cast<float (*)(float)>(&::yr::cos)>::get();
    constexpr ::yr::ScriptThunk YRSA_2 = ::yr::scriptapi::Thunk<static_cast<float (*)(float)>(&::yr::tan)>::get();
    constexpr ::yr::ScriptThunk YRSA_3 = ::yr::scriptapi::Thunk<static_cast<float (*)(float)>(&::yr::asin)>::get();
    constexpr ::yr::ScriptThunk YRSA_4 = ::yr::scriptapi::Thunk<static_cast<float (*)(float)>(&::yr::acos)>::get();
    constexpr ::yr::ScriptThunk YRSA_5 = ::yr::scriptapi::Thunk<static_cast<float (*)(float, float)>(&::yr::atan2)>::get();
    constexpr ::yr::ScriptThunk YRSA_6 = ::yr::scriptapi::Thunk<static_cast<float (*)(float)>(&::yr::sqrt)>::get();
    constexpr ::yr::ScriptThunk YRSA_7 = ::yr::scriptapi::Thunk<static_cast<float (*)(float, float)>(&::yr::pow)>::get();
    constexpr ::yr::ScriptThunk YRSA_8 = ::yr::scriptapi::Thunk<static_cast<float (*)(float)>(&::yr::floor)>::get();
    constexpr ::yr::ScriptThunk YRSA_9 = ::yr::scriptapi::Thunk<static_cast<float (*)(float)>(&::yr::ceil)>::get();
    constexpr ::yr::ScriptThunk YRSA_10 = ::yr::scriptapi::Thunk<static_cast<float (*)(float, float)>(&::yr::fmod)>::get();
    constexpr ::yr::ScriptThunk YRSA_11 = ::yr::scriptapi::Thunk<static_cast<float (::yr::vec2::*)(const ::yr::vec2 &) const>(&::yr::vec2::dot)>::get();
    constexpr ::yr::ScriptThunk YRSA_12 = ::yr::scriptapi::Thunk<static_cast<float (::yr::vec2::*)() const>(&::yr::vec2::length2)>::get();
    constexpr ::yr::ScriptThunk YRSA_13 = ::yr::scriptapi::Thunk<static_cast<float (::yr::vec2::*)() const>(&::yr::vec2::length)>::get();
    constexpr ::yr::ScriptThunk YRSA_14 = ::yr::scriptapi::Thunk<static_cast<::yr::vec2 (::yr::vec2::*)() const>(&::yr::vec2::normal)>::get();
    constexpr ::yr::ScriptThunk YRSA_15 = ::yr::scriptapi::Thunk<static_cast<void (::yr::vec2::*)()>(&::yr::vec2::normalize)>::get();
    constexpr ::yr::ScriptThunk YRSA_16 = ::yr::scriptapi::Thunk<static_cast<float (::yr::vec2::*)(const ::yr::vec2 &) const>(&::yr::vec2::distance2)>::get();
    constexpr ::yr::ScriptThunk YRSA_17 = ::yr::scriptapi::Thunk<static_cast<float (::yr::vec2::*)(const ::yr::vec2 &) const>(&::yr::vec2::distance)>::get();
    constexpr ::yr::ScriptThunk YRSA_18 = ::yr::scriptapi::Thunk<static_cast<float (::yr::vec2::*)(const ::yr::vec2 &) const>(&::yr::vec2::cross)>::get();
    constexpr ::yr::ScriptThunk YRSA_19 = ::yr::scriptapi::Thunk<static_cast<float (::yr::vec3::*)(const ::yr::vec3 &) const>(&::yr::vec3::dot)>::get();
    constexpr ::yr::ScriptThunk YRSA_20 = ::yr::scriptapi::Thunk<static_cast<float (::yr::vec3::*)() const>(&::yr::vec3::length2)>::get();
    constexpr ::yr::ScriptThunk YRSA_21 = ::yr::scriptapi::Thunk<static_cast<float (::yr::vec3::*)() const>(&::yr::vec3::length)>::get();
    constexpr ::yr::ScriptThunk YRSA_22 = ::yr::scriptapi::Thunk<static_cast<::yr::vec3 (::yr::vec3::*)() const>(&::yr::vec3::normal)>::get();
    constexpr ::yr::ScriptThunk YRSA_23 = ::yr::scriptapi::Thunk<static_cast<void (::yr::vec3::*)()>(&::yr::vec3::normalize)>::get();
    constexpr ::yr::ScriptThunk YRSA_24 = ::yr::scriptapi::Thunk<static_cast<float (::yr::vec3::*)(const ::yr::vec3 &) const>(&::yr::vec3::distance2)>::get();
    constexpr ::yr::ScriptThunk YRSA_25 = ::yr::scriptapi::Thunk<static_cast<float (::yr::vec3::*)(const ::yr::vec3 &) const>(&::yr::vec3::distance)>::get();
    constexpr ::yr::ScriptThunk YRSA_26 = ::yr::scriptapi::Thunk<static_cast<::yr::vec3 (::yr::vec3::*)(const ::yr::vec3 &) const>(&::yr::vec3::cross)>::get();
    constexpr ::yr::ScriptThunk YRSA_27 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::vec4::*)(const ::yr::vec4 &) const>(&::yr::vec4::equals_2)>::get();
    constexpr ::yr::ScriptThunk YRSA_28 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::vec4::*)(const ::yr::vec4 &) const>(&::yr::vec4::equals_3)>::get();
    constexpr ::yr::ScriptThunk YRSA_29 = ::yr::scriptapi::Thunk<static_cast<float (::yr::vec4::*)(const ::yr::vec4 &) const>(&::yr::vec4::dot)>::get();
    constexpr ::yr::ScriptThunk YRSA_30 = ::yr::scriptapi::Thunk<static_cast<float (::yr::vec4::*)() const>(&::yr::vec4::length2)>::get();
    constexpr ::yr::ScriptThunk YRSA_31 = ::yr::scriptapi::Thunk<static_cast<float (::yr::vec4::*)() const>(&::yr::vec4::length)>::get();
    constexpr ::yr::ScriptThunk YRSA_32 = ::yr::scriptapi::Thunk<static_cast<::yr::vec4 (::yr::vec4::*)() const>(&::yr::vec4::normal)>::get();
    constexpr ::yr::ScriptThunk YRSA_33 = ::yr::scriptapi::Thunk<static_cast<void (::yr::vec4::*)()>(&::yr::vec4::normalize)>::get();
    constexpr ::yr::ScriptThunk YRSA_34 = ::yr::scriptapi::Thunk<static_cast<float (::yr::vec4::*)(const ::yr::vec4 &) const>(&::yr::vec4::distance2)>::get();
    constexpr ::yr::ScriptThunk YRSA_35 = ::yr::scriptapi::Thunk<static_cast<float (::yr::vec4::*)(const ::yr::vec4 &) const>(&::yr::vec4::distance)>::get();
    constexpr ::yr::ScriptThunk YRSA_36 = ::yr::scriptapi::Thunk<static_cast<float (::yr::vec4::*)(const ::yr::vec4 &) const>(&::yr::vec4::dot_2)>::get();
    constexpr ::yr::ScriptThunk YRSA_37 = ::yr::scriptapi::Thunk<static_cast<float (::yr::vec4::*)(const ::yr::vec4 &) const>(&::yr::vec4::dot_3)>::get();
    constexpr ::yr::ScriptThunk YRSA_38 = ::yr::scriptapi::Thunk<static_cast<float (::yr::vec4::*)() const>(&::yr::vec4::length2_2)>::get();
    constexpr ::yr::ScriptThunk YRSA_39 = ::yr::scriptapi::Thunk<static_cast<float (::yr::vec4::*)() const>(&::yr::vec4::length2_3)>::get();
    constexpr ::yr::ScriptThunk YRSA_40 = ::yr::scriptapi::Thunk<static_cast<float (::yr::vec4::*)() const>(&::yr::vec4::length_2)>::get();
    constexpr ::yr::ScriptThunk YRSA_41 = ::yr::scriptapi::Thunk<static_cast<float (::yr::vec4::*)() const>(&::yr::vec4::length_3)>::get();
    constexpr ::yr::ScriptThunk YRSA_42 = ::yr::scriptapi::Thunk<static_cast<::yr::vec4 (::yr::vec4::*)() const>(&::yr::vec4::normal_2)>::get();
    constexpr ::yr::ScriptThunk YRSA_43 = ::yr::scriptapi::Thunk<static_cast<::yr::vec4 (::yr::vec4::*)() const>(&::yr::vec4::normal_3)>::get();
    constexpr ::yr::ScriptThunk YRSA_44 = ::yr::scriptapi::Thunk<static_cast<void (::yr::vec4::*)()>(&::yr::vec4::normalize_2)>::get();
    constexpr ::yr::ScriptThunk YRSA_45 = ::yr::scriptapi::Thunk<static_cast<void (::yr::vec4::*)()>(&::yr::vec4::normalize_3)>::get();
    constexpr ::yr::ScriptThunk YRSA_46 = ::yr::scriptapi::Thunk<static_cast<float (::yr::vec4::*)(const ::yr::vec4 &) const>(&::yr::vec4::distance2_2)>::get();
    constexpr ::yr::ScriptThunk YRSA_47 = ::yr::scriptapi::Thunk<static_cast<float (::yr::vec4::*)(const ::yr::vec4 &) const>(&::yr::vec4::distance2_3)>::get();
    constexpr ::yr::ScriptThunk YRSA_48 = ::yr::scriptapi::Thunk<static_cast<float (::yr::vec4::*)(const ::yr::vec4 &) const>(&::yr::vec4::distance_2)>::get();
    constexpr ::yr::ScriptThunk YRSA_49 = ::yr::scriptapi::Thunk<static_cast<float (::yr::vec4::*)(const ::yr::vec4 &) const>(&::yr::vec4::distance_3)>::get();
    constexpr ::yr::ScriptThunk YRSA_50 = ::yr::scriptapi::Thunk<static_cast<::yr::vec4 (::yr::vec4::*)(const ::yr::vec4 &) const>(&::yr::vec4::cross_3)>::get();
    constexpr ::yr::ScriptThunk YRSA_51 = ::yr::scriptapi::Thunk<static_cast<float (::yr::vec4::*)(const ::yr::vec4 &) const>(&::yr::vec4::cross_2)>::get();
    constexpr ::yr::ScriptThunk YRSA_52 = ::yr::scriptapi::Thunk<static_cast<::yr::vec4 (::yr::vec4::*)() const>(&::yr::vec4::xxxx)>::get();
    constexpr ::yr::ScriptThunk YRSA_53 = ::yr::scriptapi::Thunk<static_cast<::yr::vec4 (::yr::vec4::*)() const>(&::yr::vec4::yyyy)>::get();
    constexpr ::yr::ScriptThunk YRSA_54 = ::yr::scriptapi::Thunk<static_cast<::yr::vec4 (::yr::vec4::*)() const>(&::yr::vec4::zzzz)>::get();
    constexpr ::yr::ScriptThunk YRSA_55 = ::yr::scriptapi::Thunk<static_cast<::yr::vec4 (::yr::vec4::*)() const>(&::yr::vec4::wwww)>::get();
    constexpr ::yr::ScriptThunk YRSA_56 = ::yr::scriptapi::Thunk<static_cast<::yr::vec4 (::yr::vec4::*)() const>(&::yr::vec4::yzxw)>::get();
    constexpr ::yr::ScriptThunk YRSA_57 = ::yr::scriptapi::Thunk<static_cast<::yr::vec4 (::yr::vec4::*)() const>(&::yr::vec4::zxyw)>::get();
    constexpr ::yr::ScriptThunk YRSA_58 = ::yr::scriptapi::Thunk<static_cast<::yr::rmat4 (::yr::rmat4::*)() const>(&::yr::rmat4::transpose)>::get();
    constexpr ::yr::ScriptThunk YRSA_59 = ::yr::scriptapi::Thunk<static_cast<float (::yr::rmat4::*)() const>(&::yr::rmat4::det)>::get();
    constexpr ::yr::ScriptThunk YRSA_60 = ::yr::scriptapi::Thunk<static_cast<float (::yr::rmat4::*)() const>(&::yr::rmat4::trace)>::get();
    constexpr ::yr::ScriptThunk YRSA_61 = ::yr::scriptapi::Thunk<static_cast<const ::yr::cmat4 & (::yr::rmat4::*)() const>(&::yr::rmat4::asTransposed)>::get();
    constexpr ::yr::ScriptThunk YRSA_62 = ::yr::scriptapi::Thunk<static_cast<::yr::rmat4 (*)(float, float, float)>(&::yr::rmat4::translate)>::get();
    constexpr ::yr::ScriptThunk YRSA_63 = ::yr::scriptapi::Thunk<static_cast<::yr::rmat4 (*)(const ::yr::vec3 &)>(&::yr::rmat4::translate)>::get();
    constexpr ::yr::ScriptThunk YRSA_64 = ::yr::scriptapi::Thunk<static_cast<::yr::rmat4 (*)(float, float, float)>(&::yr::rmat4::scale)>::get();
    constexpr ::yr::ScriptThunk YRSA_65 = ::yr::scriptapi::Thunk<static_cast<::yr::rmat4 (*)(const ::yr::vec3 &)>(&::yr::rmat4::scale)>::get();
    constexpr ::yr::ScriptThunk YRSA_66 = ::yr::scriptapi::Thunk<static_cast<::yr::rmat4 (*)(const ::yr::quat &)>(&::yr::rmat4::rotate)>::get();
    constexpr ::yr::ScriptThunk YRSA_67 = ::yr::scriptapi::Thunk<static_cast<::yr::rmat4 (*)(const ::yr::vec3 &, float)>(&::yr::rmat4::rotate)>::get();
    constexpr ::yr::ScriptThunk YRSA_68 = ::yr::scriptapi::Thunk<static_cast<::yr::rmat4 (*)(const ::yr::vec3 &, const ::yr::quat &, const ::yr::vec3 &)>(&::yr::rmat4::TRS)>::get();
    constexpr ::yr::ScriptThunk YRSA_69 = ::yr::scriptapi::Thunk<static_cast<::yr::rmat4 (*)(const ::yr::vec3 &, const ::yr::quat &, const ::yr::vec3 &)>(&::yr::rmat4::iTRS)>::get();
    constexpr ::yr::ScriptThunk YRSA_70 = ::yr::scriptapi::Thunk<static_cast<::yr::rmat4 (*)(const ::yr::vec3 &, const ::yr::quat &, const ::yr::vec3 &, const ::yr::vec3 &)>(&::yr::rmat4::TRHS)>::get();
    constexpr ::yr::ScriptThunk YRSA_71 = ::yr::scriptapi::Thunk<static_cast<::yr::rmat4 (*)(const ::yr::vec3 &, const ::yr::quat &, const ::yr::vec3 &, const ::yr::vec3 &)>(&::yr::rmat4::iTRHS)>::get();
    constexpr ::yr::ScriptThunk YRSA_72 = ::yr::scriptapi::Thunk<static_cast<::yr::cmat4 (::yr::cmat4::*)() const>(&::yr::cmat4::transpose)>::get();
    constexpr ::yr::ScriptThunk YRSA_73 = ::yr::scriptapi::Thunk<static_cast<float (::yr::cmat4::*)() const>(&::yr::cmat4::det)>::get();
    constexpr ::yr::ScriptThunk YRSA_74 = ::yr::scriptapi::Thunk<static_cast<float (::yr::cmat4::*)() const>(&::yr::cmat4::trace)>::get();
    constexpr ::yr::ScriptThunk YRSA_75 = ::yr::scriptapi::Thunk<static_cast<const ::yr::rmat4 & (::yr::cmat4::*)() const>(&::yr::cmat4::asTransposed)>::get();
    constexpr ::yr::ScriptThunk YRSA_76 = ::yr::scriptapi::Thunk<static_cast<::yr::cmat4 (*)(float, float, float)>(&::yr::cmat4::translate)>::get();
    constexpr ::yr::ScriptThunk YRSA_77 = ::yr::scriptapi::Thunk<static_cast<::yr::cmat4 (*)(const ::yr::vec3 &)>(&::yr::cmat4::translate)>::get();
    constexpr ::yr::ScriptThunk YRSA_78 = ::yr::scriptapi::Thunk<static_cast<::yr::cmat4 (*)(float, float, float)>(&::yr::cmat4::scale)>::get();
    constexpr ::yr::ScriptThunk YRSA_79 = ::yr::scriptapi::Thunk<static_cast<::yr::cmat4 (*)(const ::yr::vec3 &)>(&::yr::cmat4::scale)>::get();
    constexpr ::yr::ScriptThunk YRSA_80 = ::yr::scriptapi::Thunk<static_cast<::yr::cmat4 (*)(const ::yr::quat &)>(&::yr::cmat4::rotate)>::get();
    constexpr ::yr::ScriptThunk YRSA_81 = ::yr::scriptapi::Thunk<static_cast<::yr::cmat4 (*)(const ::yr::vec3 &, float)>(&::yr::cmat4::rotate)>::get();
    constexpr ::yr::ScriptThunk YRSA_82 = ::yr::scriptapi::Thunk<static_cast<::yr::cmat4 (*)(const ::yr::vec3 &, const ::yr::quat &, const ::yr::vec3 &)>(&::yr::cmat4::TRS)>::get();
    constexpr ::yr::ScriptThunk YRSA_83 = ::yr::scriptapi::Thunk<static_cast<::yr::cmat4 (*)(const ::yr::vec3 &, const ::yr::quat &, const ::yr::vec3 &)>(&::yr::cmat4::iTRS)>::get();
    constexpr ::yr::ScriptThunk YRSA_84 = ::yr::scriptapi::Thunk<static_cast<::yr::cmat4 (*)(const ::yr::vec3 &, const ::yr::quat &, const ::yr::vec3 &, const ::yr::vec3 &)>(&::yr::cmat4::TRHS)>::get();
    constexpr ::yr::ScriptThunk YRSA_85 = ::yr::scriptapi::Thunk<static_cast<::yr::cmat4 (*)(const ::yr::vec3 &, const ::yr::quat &, const ::yr::vec3 &, const ::yr::vec3 &)>(&::yr::cmat4::iTRHS)>::get();
    constexpr ::yr::ScriptThunk YRSA_86 = ::yr::scriptapi::Thunk<static_cast<::yr::rmat3 (::yr::rmat3::*)() const>(&::yr::rmat3::transpose)>::get();
    constexpr ::yr::ScriptThunk YRSA_87 = ::yr::scriptapi::Thunk<static_cast<float (::yr::rmat3::*)() const>(&::yr::rmat3::det)>::get();
    constexpr ::yr::ScriptThunk YRSA_88 = ::yr::scriptapi::Thunk<static_cast<float (::yr::rmat3::*)() const>(&::yr::rmat3::trace)>::get();
    constexpr ::yr::ScriptThunk YRSA_89 = ::yr::scriptapi::Thunk<static_cast<const ::yr::cmat3 & (::yr::rmat3::*)() const>(&::yr::rmat3::asTransposed)>::get();
    constexpr ::yr::ScriptThunk YRSA_90 = ::yr::scriptapi::Thunk<static_cast<::yr::rmat3 (*)(float, float, float)>(&::yr::rmat3::scale)>::get();
    constexpr ::yr::ScriptThunk YRSA_91 = ::yr::scriptapi::Thunk<static_cast<::yr::rmat3 (*)(const ::yr::vec3 &)>(&::yr::rmat3::scale)>::get();
    constexpr ::yr::ScriptThunk YRSA_92 = ::yr::scriptapi::Thunk<static_cast<::yr::rmat3 (*)(const ::yr::quat &)>(&::yr::rmat3::rotate)>::get();
    constexpr ::yr::ScriptThunk YRSA_93 = ::yr::scriptapi::Thunk<static_cast<::yr::rmat3 (*)(const ::yr::vec3 &, float)>(&::yr::rmat3::rotate)>::get();
    constexpr ::yr::ScriptThunk YRSA_94 = ::yr::scriptapi::Thunk<static_cast<::yr::rmat3 (*)(float, float)>(&::yr::rmat3::translate2D)>::get();
    constexpr ::yr::ScriptThunk YRSA_95 = ::yr::scriptapi::Thunk<static_cast<::yr::rmat3 (*)(const ::yr::vec2 &)>(&::yr::rmat3::translate2D)>::get();
    constexpr ::yr::ScriptThunk YRSA_96 = ::yr::scriptapi::Thunk<static_cast<::yr::rmat3 (*)(float, float)>(&::yr::rmat3::scale2D)>::get();
    constexpr ::yr::ScriptThunk YRSA_97 = ::yr::scriptapi::Thunk<static_cast<::yr::rmat3 (*)(const ::yr::vec2 &)>(&::yr::rmat3::scale2D)>::get();
    constexpr ::yr::ScriptThunk YRSA_98 = ::yr::scriptapi::Thunk<static_cast<::yr::rmat3 (*)(float)>(&::yr::rmat3::rotate2D)>::get();
    constexpr ::yr::ScriptThunk YRSA_99 = ::yr::scriptapi::Thunk<static_cast<::yr::rmat3 (*)(const ::yr::complex &)>(&::yr::rmat3::rotate2D)>::get();
    constexpr ::yr::ScriptThunk YRSA_100 = ::yr::scriptapi::Thunk<static_cast<::yr::rmat3 (*)(const ::yr::vec2 &, const ::yr::complex &, const ::yr::vec2 &)>(&::yr::rmat3::TRS2D)>::get();
    constexpr ::yr::ScriptThunk YRSA_101 = ::yr::scriptapi::Thunk<static_cast<::yr::rmat3 (*)(const ::yr::vec2 &, float, const ::yr::vec2 &)>(&::yr::rmat3::TRS2D)>::get();
    constexpr ::yr::ScriptThunk YRSA_102 = ::yr::scriptapi::Thunk<static_cast<::yr::rmat3 (*)(const ::yr::vec2 &, const ::yr::complex &, const ::yr::vec2 &)>(&::yr::rmat3::iTRS2D)>::get();
    constexpr ::yr::ScriptThunk YRSA_103 = ::yr::scriptapi::Thunk<static_cast<::yr::rmat3 (*)(const ::yr::vec2 &, float, const ::yr::vec2 &)>(&::yr::rmat3::iTRS2D)>::get();
    constexpr ::yr::ScriptThunk YRSA_104 = ::yr::scriptapi::Thunk<static_cast<::yr::rmat3 (*)(const ::yr::vec2 &, const ::yr::complex &, float, const ::yr::vec2 &)>(&::yr::rmat3::TRHS2D)>::get();
    constexpr ::yr::ScriptThunk YRSA_105 = ::yr::scriptapi::Thunk<static_cast<::yr::rmat3 (*)(const ::yr::vec2 &, const ::yr::complex &, float, const ::yr::vec2 &)>(&::yr::rmat3::iTRHS2D)>::get();
    constexpr ::yr::ScriptThunk YRSA_106 = ::yr::scriptapi::Thunk<static_cast<::yr::cmat3 (::yr::cmat3::*)() const>(&::yr::cmat3::transpose)>::get();
    constexpr ::yr::ScriptThunk YRSA_107 = ::yr::scriptapi::Thunk<static_cast<float (::yr::cmat3::*)() const>(&::yr::cmat3::det)>::get();
    constexpr ::yr::ScriptThunk YRSA_108 = ::yr::scriptapi::Thunk<static_cast<float (::yr::cmat3::*)() const>(&::yr::cmat3::trace)>::get();
    constexpr ::yr::ScriptThunk YRSA_109 = ::yr::scriptapi::Thunk<static_cast<const ::yr::rmat3 & (::yr::cmat3::*)() const>(&::yr::cmat3::asTransposed)>::get();
    constexpr ::yr::ScriptThunk YRSA_110 = ::yr::scriptapi::Thunk<static_cast<::yr::cmat3 (*)(float, float, float)>(&::yr::cmat3::scale)>::get();
    constexpr ::yr::ScriptThunk YRSA_111 = ::yr::scriptapi::Thunk<static_cast<::yr::cmat3 (*)(const ::yr::vec3 &)>(&::yr::cmat3::scale)>::get();
    constexpr ::yr::ScriptThunk YRSA_112 = ::yr::scriptapi::Thunk<static_cast<::yr::cmat3 (*)(const ::yr::quat &)>(&::yr::cmat3::rotate)>::get();
    constexpr ::yr::ScriptThunk YRSA_113 = ::yr::scriptapi::Thunk<static_cast<::yr::cmat3 (*)(const ::yr::vec3 &, float)>(&::yr::cmat3::rotate)>::get();
    constexpr ::yr::ScriptThunk YRSA_114 = ::yr::scriptapi::Thunk<static_cast<::yr::cmat3 (*)(float, float)>(&::yr::cmat3::translate2D)>::get();
    constexpr ::yr::ScriptThunk YRSA_115 = ::yr::scriptapi::Thunk<static_cast<::yr::cmat3 (*)(const ::yr::vec2 &)>(&::yr::cmat3::translate2D)>::get();
    constexpr ::yr::ScriptThunk YRSA_116 = ::yr::scriptapi::Thunk<static_cast<::yr::cmat3 (*)(float, float)>(&::yr::cmat3::scale2D)>::get();
    constexpr ::yr::ScriptThunk YRSA_117 = ::yr::scriptapi::Thunk<static_cast<::yr::cmat3 (*)(const ::yr::vec2 &)>(&::yr::cmat3::scale2D)>::get();
    constexpr ::yr::ScriptThunk YRSA_118 = ::yr::scriptapi::Thunk<static_cast<::yr::cmat3 (*)(float)>(&::yr::cmat3::rotate2D)>::get();
    constexpr ::yr::ScriptThunk YRSA_119 = ::yr::scriptapi::Thunk<static_cast<::yr::cmat3 (*)(const ::yr::complex &)>(&::yr::cmat3::rotate2D)>::get();
    constexpr ::yr::ScriptThunk YRSA_120 = ::yr::scriptapi::Thunk<static_cast<::yr::cmat3 (*)(const ::yr::vec2 &, const ::yr::complex &, const ::yr::vec2 &)>(&::yr::cmat3::TRS2D)>::get();
    constexpr ::yr::ScriptThunk YRSA_121 = ::yr::scriptapi::Thunk<static_cast<::yr::cmat3 (*)(const ::yr::vec2 &, float, const ::yr::vec2 &)>(&::yr::cmat3::TRS2D)>::get();
    constexpr ::yr::ScriptThunk YRSA_122 = ::yr::scriptapi::Thunk<static_cast<::yr::cmat3 (*)(const ::yr::vec2 &, const ::yr::complex &, const ::yr::vec2 &)>(&::yr::cmat3::iTRS2D)>::get();
    constexpr ::yr::ScriptThunk YRSA_123 = ::yr::scriptapi::Thunk<static_cast<::yr::cmat3 (*)(const ::yr::vec2 &, float, const ::yr::vec2 &)>(&::yr::cmat3::iTRS2D)>::get();
    constexpr ::yr::ScriptThunk YRSA_124 = ::yr::scriptapi::Thunk<static_cast<::yr::cmat3 (*)(const ::yr::vec2 &, const ::yr::complex &, float, const ::yr::vec2 &)>(&::yr::cmat3::TRHS2D)>::get();
    constexpr ::yr::ScriptThunk YRSA_125 = ::yr::scriptapi::Thunk<static_cast<::yr::cmat3 (*)(const ::yr::vec2 &, const ::yr::complex &, float, const ::yr::vec2 &)>(&::yr::cmat3::iTRHS2D)>::get();
    constexpr ::yr::ScriptThunk YRSA_126 = ::yr::scriptapi::Thunk<static_cast<float (::yr::quat::*)(const ::yr::quat &) const>(&::yr::quat::dot)>::get();
    constexpr ::yr::ScriptThunk YRSA_127 = ::yr::scriptapi::Thunk<static_cast<float (::yr::quat::*)() const>(&::yr::quat::length2)>::get();
    constexpr ::yr::ScriptThunk YRSA_128 = ::yr::scriptapi::Thunk<static_cast<float (::yr::quat::*)() const>(&::yr::quat::length)>::get();
    constexpr ::yr::ScriptThunk YRSA_129 = ::yr::scriptapi::Thunk<static_cast<::yr::quat (::yr::quat::*)() const>(&::yr::quat::normal)>::get();
    constexpr ::yr::ScriptThunk YRSA_130 = ::yr::scriptapi::Thunk<static_cast<void (::yr::quat::*)()>(&::yr::quat::normalize)>::get();
    constexpr ::yr::ScriptThunk YRSA_131 = ::yr::scriptapi::Thunk<static_cast<::yr::quat (::yr::quat::*)() const>(&::yr::quat::conjugate)>::get();
    constexpr ::yr::ScriptThunk YRSA_132 = ::yr::scriptapi::Thunk<static_cast<::yr::vec4 (::yr::quat::*)(const ::yr::vec4 &) const>(&::yr::quat::rotate)>::get();
    constexpr ::yr::ScriptThunk YRSA_133 = ::yr::scriptapi::Thunk<static_cast<::yr::vec3 (::yr::quat::*)(const ::yr::vec3 &) const>(&::yr::quat::rotate)>::get();
    constexpr ::yr::ScriptThunk YRSA_134 = ::yr::scriptapi::Thunk<static_cast<::yr::rmat4 (::yr::quat::*)() const>(&::yr::quat::toRmat4)>::get();
    constexpr ::yr::ScriptThunk YRSA_135 = ::yr::scriptapi::Thunk<static_cast<::yr::cmat4 (::yr::quat::*)() const>(&::yr::quat::toCmat4)>::get();
    constexpr ::yr::ScriptThunk YRSA_136 = ::yr::scriptapi::Thunk<static_cast<::yr::rmat3 (::yr::quat::*)() const>(&::yr::quat::toRmat3)>::get();
    constexpr ::yr::ScriptThunk YRSA_137 = ::yr::scriptapi::Thunk<static_cast<::yr::cmat3 (::yr::quat::*)() const>(&::yr::quat::toCmat3)>::get();
    constexpr ::yr::ScriptThunk YRSA_138 = ::yr::scriptapi::Thunk<static_cast<::yr::quat (*)(const ::yr::vec3 &, float)>(&::yr::quat::rotation)>::get();
    constexpr ::yr::ScriptThunk YRSA_139 = ::yr::scriptapi::Thunk<static_cast<::yr::quat (*)(const ::yr::vec3 &, float)>(&::yr::quat::rotationByUnit)>::get();
    constexpr ::yr::ScriptThunk YRSA_140 = ::yr::scriptapi::Thunk<static_cast<::yr::quat (*)(const ::yr::rmat3 &)>(&::yr::quat::fromRotation)>::get();
    constexpr ::yr::ScriptThunk YRSA_141 = ::yr::scriptapi::Thunk<static_cast<::yr::quat (*)(const ::yr::cmat3 &)>(&::yr::quat::fromRotation)>::get();
    constexpr ::yr::ScriptThunk YRSA_142 = ::yr::scriptapi::Thunk<static_cast<::yr::quat (*)(const ::yr::rmat4 &)>(&::yr::quat::fromRotation)>::get();
    constexpr ::yr::ScriptThunk YRSA_143 = ::yr::scriptapi::Thunk<static_cast<::yr::quat (*)(const ::yr::cmat4 &)>(&::yr::quat::fromRotation)>::get();
    constexpr ::yr::ScriptThunk YRSA_144 = ::yr::scriptapi::Thunk<static_cast<::yr::quat (*)(float, float, float, ::yr::EulerOrder)>(&::yr::quat::fromEuler)>::get();
    constexpr ::yr::ScriptThunk YRSA_145 = ::yr::scriptapi::Thunk<static_cast<::yr::quat (*)(const ::yr::quat &, const ::yr::quat &, float)>(&::yr::nlerp)>::get();
    constexpr ::yr::ScriptThunk YRSA_146 = ::yr::scriptapi::Thunk<static_cast<::yr::quat (*)(const ::yr::quat &, const ::yr::quat &, float)>(&::yr::slerp)>::get();
    constexpr ::yr::ScriptThunk YRSA_147 = ::yr::scriptapi::Thunk<static_cast<float (::yr::complex::*)(const ::yr::complex &) const>(&::yr::complex::dot)>::get();
    constexpr ::yr::ScriptThunk YRSA_148 = ::yr::scriptapi::Thunk<static_cast<float (::yr::complex::*)() const>(&::yr::complex::length2)>::get();
    constexpr ::yr::ScriptThunk YRSA_149 = ::yr::scriptapi::Thunk<static_cast<float (::yr::complex::*)() const>(&::yr::complex::length)>::get();
    constexpr ::yr::ScriptThunk YRSA_150 = ::yr::scriptapi::Thunk<static_cast<::yr::complex (::yr::complex::*)() const>(&::yr::complex::normal)>::get();
    constexpr ::yr::ScriptThunk YRSA_151 = ::yr::scriptapi::Thunk<static_cast<void (::yr::complex::*)()>(&::yr::complex::normalize)>::get();
    constexpr ::yr::ScriptThunk YRSA_152 = ::yr::scriptapi::Thunk<static_cast<::yr::complex (::yr::complex::*)() const>(&::yr::complex::conjugate)>::get();
    constexpr ::yr::ScriptThunk YRSA_153 = ::yr::scriptapi::Thunk<static_cast<float (::yr::complex::*)() const>(&::yr::complex::angle)>::get();
    constexpr ::yr::ScriptThunk YRSA_154 = ::yr::scriptapi::Thunk<static_cast<::yr::vec2 (::yr::complex::*)(const ::yr::vec2 &) const>(&::yr::complex::rotate)>::get();
    constexpr ::yr::ScriptThunk YRSA_155 = ::yr::scriptapi::Thunk<static_cast<::yr::rmat3 (::yr::complex::*)() const>(&::yr::complex::toRmat3)>::get();
    constexpr ::yr::ScriptThunk YRSA_156 = ::yr::scriptapi::Thunk<static_cast<::yr::cmat3 (::yr::complex::*)() const>(&::yr::complex::toCmat3)>::get();
    constexpr ::yr::ScriptThunk YRSA_157 = ::yr::scriptapi::Thunk<static_cast<::yr::complex (*)(float)>(&::yr::complex::rotation)>::get();
    constexpr ::yr::ScriptThunk YRSA_158 = ::yr::scriptapi::Thunk<static_cast<::yr::complex (*)(const ::yr::complex &, const ::yr::complex &, float)>(&::yr::nlerp)>::get();
    constexpr ::yr::ScriptThunk YRSA_159 = ::yr::scriptapi::Thunk<static_cast<::yr::complex (*)(const ::yr::complex &, const ::yr::complex &, float)>(&::yr::slerp)>::get();
    constexpr ::yr::ScriptThunk YRSA_160 = ::yr::scriptapi::Thunk<static_cast<::yr::vec3 (*)(const ::yr::rmat4 &, const ::yr::vec3 &)>(&::yr::transformPoint)>::get();
    constexpr ::yr::ScriptThunk YRSA_161 = ::yr::scriptapi::Thunk<static_cast<::yr::vec3 (*)(const ::yr::cmat4 &, const ::yr::vec3 &)>(&::yr::transformPoint)>::get();
    constexpr ::yr::ScriptThunk YRSA_162 = ::yr::scriptapi::Thunk<static_cast<::yr::vec3 (*)(const ::yr::rmat4 &, const ::yr::vec3 &)>(&::yr::transformDir)>::get();
    constexpr ::yr::ScriptThunk YRSA_163 = ::yr::scriptapi::Thunk<static_cast<::yr::vec3 (*)(const ::yr::cmat4 &, const ::yr::vec3 &)>(&::yr::transformDir)>::get();
    constexpr ::yr::ScriptThunk YRSA_164 = ::yr::scriptapi::Thunk<static_cast<::yr::vec2 (*)(const ::yr::rmat3 &, const ::yr::vec2 &)>(&::yr::transformPoint)>::get();
    constexpr ::yr::ScriptThunk YRSA_165 = ::yr::scriptapi::Thunk<static_cast<::yr::vec2 (*)(const ::yr::cmat3 &, const ::yr::vec2 &)>(&::yr::transformPoint)>::get();
    constexpr ::yr::ScriptThunk YRSA_166 = ::yr::scriptapi::Thunk<static_cast<::yr::vec2 (*)(const ::yr::rmat3 &, const ::yr::vec2 &)>(&::yr::transformDir)>::get();
    constexpr ::yr::ScriptThunk YRSA_167 = ::yr::scriptapi::Thunk<static_cast<::yr::vec2 (*)(const ::yr::cmat3 &, const ::yr::vec2 &)>(&::yr::transformDir)>::get();
    constexpr ::yr::ScriptThunk YRSA_168 = ::yr::scriptapi::Thunk<static_cast<float (*)(float)>(&::yr::srgbToLinear)>::get();
    constexpr ::yr::ScriptThunk YRSA_169 = ::yr::scriptapi::Thunk<static_cast<float (*)(float)>(&::yr::linearToSrgb)>::get();
}

namespace yr {
    namespace {
    const ::yr::ScriptApiType TYPES[] = {
        { "yr::vec2", "struct", "", sizeof(::yr::vec2), alignof(::yr::vec2), ::yr::scriptapi::TypeOf<::yr::vec2>::ops(), &::yr::typeId<::yr::vec2>, ::yr::scriptapi::TypeOf<::yr::vec2>::flags(false) },
        { "yr::vec3", "struct", "", sizeof(::yr::vec3), alignof(::yr::vec3), ::yr::scriptapi::TypeOf<::yr::vec3>::ops(), &::yr::typeId<::yr::vec3>, ::yr::scriptapi::TypeOf<::yr::vec3>::flags(false) },
        { "yr::vec4", "struct", "", sizeof(::yr::vec4), alignof(::yr::vec4), ::yr::scriptapi::TypeOf<::yr::vec4>::ops(), &::yr::typeId<::yr::vec4>, ::yr::scriptapi::TypeOf<::yr::vec4>::flags(false) },
        { "yr::cmat4", "struct", "", sizeof(::yr::cmat4), alignof(::yr::cmat4), ::yr::scriptapi::TypeOf<::yr::cmat4>::ops(), &::yr::typeId<::yr::cmat4>, ::yr::scriptapi::TypeOf<::yr::cmat4>::flags(false) },
        { "yr::rmat3", "struct", "", sizeof(::yr::rmat3), alignof(::yr::rmat3), ::yr::scriptapi::TypeOf<::yr::rmat3>::ops(), &::yr::typeId<::yr::rmat3>, ::yr::scriptapi::TypeOf<::yr::rmat3>::flags(false) },
        { "yr::cmat3", "struct", "", sizeof(::yr::cmat3), alignof(::yr::cmat3), ::yr::scriptapi::TypeOf<::yr::cmat3>::ops(), &::yr::typeId<::yr::cmat3>, ::yr::scriptapi::TypeOf<::yr::cmat3>::flags(false) },
        { "yr::quat", "struct", "", sizeof(::yr::quat), alignof(::yr::quat), ::yr::scriptapi::TypeOf<::yr::quat>::ops(), &::yr::typeId<::yr::quat>, ::yr::scriptapi::TypeOf<::yr::quat>::flags(false) },
        { "yr::complex", "struct", "", sizeof(::yr::complex), alignof(::yr::complex), ::yr::scriptapi::TypeOf<::yr::complex>::ops(), &::yr::typeId<::yr::complex>, ::yr::scriptapi::TypeOf<::yr::complex>::flags(false) },
        { "yr::rmat4", "struct", "", sizeof(::yr::rmat4), alignof(::yr::rmat4), ::yr::scriptapi::TypeOf<::yr::rmat4>::ops(), &::yr::typeId<::yr::rmat4>, ::yr::scriptapi::TypeOf<::yr::rmat4>::flags(false) },
        { "yr::EulerOrder", "enum", "", sizeof(::yr::EulerOrder), alignof(::yr::EulerOrder), ::yr::scriptapi::TypeOf<::yr::EulerOrder>::ops(), &::yr::typeId<::yr::EulerOrder>, ::yr::scriptapi::TypeOf<::yr::EulerOrder>::flags(false) },
    };
    const ::yr::ScriptApiField FIELDS[] = {
        { "yr::complex", "re", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::complex*>(o)->re)); } },
        { "yr::complex", "im", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::complex*>(o)->im)); } },
    };
    const ::yr::ScriptApiFunction FUNCTIONS[] = {
        { "", "yr::sin", "float (float)", ::yr::YRSA_0, uint8_t(0 | 0) },
        { "", "yr::cos", "float (float)", ::yr::YRSA_1, uint8_t(0 | 0) },
        { "", "yr::tan", "float (float)", ::yr::YRSA_2, uint8_t(0 | 0) },
        { "", "yr::asin", "float (float)", ::yr::YRSA_3, uint8_t(0 | 0) },
        { "", "yr::acos", "float (float)", ::yr::YRSA_4, uint8_t(0 | 0) },
        { "", "yr::atan2", "float (float, float)", ::yr::YRSA_5, uint8_t(0 | 0) },
        { "", "yr::sqrt", "float (float)", ::yr::YRSA_6, uint8_t(0 | 0) },
        { "", "yr::pow", "float (float, float)", ::yr::YRSA_7, uint8_t(0 | 0) },
        { "", "yr::floor", "float (float)", ::yr::YRSA_8, uint8_t(0 | 0) },
        { "", "yr::ceil", "float (float)", ::yr::YRSA_9, uint8_t(0 | 0) },
        { "", "yr::fmod", "float (float, float)", ::yr::YRSA_10, uint8_t(0 | 0) },
        { "yr::vec2", "dot", "float (const vec2 &) const", ::yr::YRSA_11, uint8_t(0 | 0) },
        { "yr::vec2", "length2", "float () const", ::yr::YRSA_12, uint8_t(0 | 0) },
        { "yr::vec2", "length", "float () const", ::yr::YRSA_13, uint8_t(0 | 0) },
        { "yr::vec2", "normal", "vec2 () const", ::yr::YRSA_14, uint8_t(0 | 0) },
        { "yr::vec2", "normalize", "void ()", ::yr::YRSA_15, uint8_t(0 | 0) },
        { "yr::vec2", "distance2", "float (const vec2 &) const", ::yr::YRSA_16, uint8_t(0 | 0) },
        { "yr::vec2", "distance", "float (const vec2 &) const", ::yr::YRSA_17, uint8_t(0 | 0) },
        { "yr::vec2", "cross", "float (const vec2 &) const", ::yr::YRSA_18, uint8_t(0 | 0) },
        { "yr::vec3", "dot", "float (const vec3 &) const", ::yr::YRSA_19, uint8_t(0 | 0) },
        { "yr::vec3", "length2", "float () const", ::yr::YRSA_20, uint8_t(0 | 0) },
        { "yr::vec3", "length", "float () const", ::yr::YRSA_21, uint8_t(0 | 0) },
        { "yr::vec3", "normal", "vec3 () const", ::yr::YRSA_22, uint8_t(0 | 0) },
        { "yr::vec3", "normalize", "void ()", ::yr::YRSA_23, uint8_t(0 | 0) },
        { "yr::vec3", "distance2", "float (const vec3 &) const", ::yr::YRSA_24, uint8_t(0 | 0) },
        { "yr::vec3", "distance", "float (const vec3 &) const", ::yr::YRSA_25, uint8_t(0 | 0) },
        { "yr::vec3", "cross", "vec3 (const vec3 &) const", ::yr::YRSA_26, uint8_t(0 | 0) },
        { "yr::vec4", "equals_2", "bool (const vec4 &) const", ::yr::YRSA_27, uint8_t(0 | 0) },
        { "yr::vec4", "equals_3", "bool (const vec4 &) const", ::yr::YRSA_28, uint8_t(0 | 0) },
        { "yr::vec4", "dot", "float (const vec4 &) const", ::yr::YRSA_29, uint8_t(0 | 0) },
        { "yr::vec4", "length2", "float () const", ::yr::YRSA_30, uint8_t(0 | 0) },
        { "yr::vec4", "length", "float () const", ::yr::YRSA_31, uint8_t(0 | 0) },
        { "yr::vec4", "normal", "vec4 () const", ::yr::YRSA_32, uint8_t(0 | 0) },
        { "yr::vec4", "normalize", "void ()", ::yr::YRSA_33, uint8_t(0 | 0) },
        { "yr::vec4", "distance2", "float (const vec4 &) const", ::yr::YRSA_34, uint8_t(0 | 0) },
        { "yr::vec4", "distance", "float (const vec4 &) const", ::yr::YRSA_35, uint8_t(0 | 0) },
        { "yr::vec4", "dot_2", "float (const vec4 &) const", ::yr::YRSA_36, uint8_t(0 | 0) },
        { "yr::vec4", "dot_3", "float (const vec4 &) const", ::yr::YRSA_37, uint8_t(0 | 0) },
        { "yr::vec4", "length2_2", "float () const", ::yr::YRSA_38, uint8_t(0 | 0) },
        { "yr::vec4", "length2_3", "float () const", ::yr::YRSA_39, uint8_t(0 | 0) },
        { "yr::vec4", "length_2", "float () const", ::yr::YRSA_40, uint8_t(0 | 0) },
        { "yr::vec4", "length_3", "float () const", ::yr::YRSA_41, uint8_t(0 | 0) },
        { "yr::vec4", "normal_2", "vec4 () const", ::yr::YRSA_42, uint8_t(0 | 0) },
        { "yr::vec4", "normal_3", "vec4 () const", ::yr::YRSA_43, uint8_t(0 | 0) },
        { "yr::vec4", "normalize_2", "void ()", ::yr::YRSA_44, uint8_t(0 | 0) },
        { "yr::vec4", "normalize_3", "void ()", ::yr::YRSA_45, uint8_t(0 | 0) },
        { "yr::vec4", "distance2_2", "float (const vec4 &) const", ::yr::YRSA_46, uint8_t(0 | 0) },
        { "yr::vec4", "distance2_3", "float (const vec4 &) const", ::yr::YRSA_47, uint8_t(0 | 0) },
        { "yr::vec4", "distance_2", "float (const vec4 &) const", ::yr::YRSA_48, uint8_t(0 | 0) },
        { "yr::vec4", "distance_3", "float (const vec4 &) const", ::yr::YRSA_49, uint8_t(0 | 0) },
        { "yr::vec4", "cross_3", "vec4 (const vec4 &) const", ::yr::YRSA_50, uint8_t(0 | 0) },
        { "yr::vec4", "cross_2", "float (const vec4 &) const", ::yr::YRSA_51, uint8_t(0 | 0) },
        { "yr::vec4", "xxxx", "vec4 () const", ::yr::YRSA_52, uint8_t(0 | 0) },
        { "yr::vec4", "yyyy", "vec4 () const", ::yr::YRSA_53, uint8_t(0 | 0) },
        { "yr::vec4", "zzzz", "vec4 () const", ::yr::YRSA_54, uint8_t(0 | 0) },
        { "yr::vec4", "wwww", "vec4 () const", ::yr::YRSA_55, uint8_t(0 | 0) },
        { "yr::vec4", "yzxw", "vec4 () const", ::yr::YRSA_56, uint8_t(0 | 0) },
        { "yr::vec4", "zxyw", "vec4 () const", ::yr::YRSA_57, uint8_t(0 | 0) },
        { "yr::rmat4", "transpose", "rmat4 () const", ::yr::YRSA_58, uint8_t(0 | 0) },
        { "yr::rmat4", "det", "float () const", ::yr::YRSA_59, uint8_t(0 | 0) },
        { "yr::rmat4", "trace", "float () const", ::yr::YRSA_60, uint8_t(0 | 0) },
        { "yr::rmat4", "asTransposed", "const cmat4 &() const", ::yr::YRSA_61, uint8_t(0 | 0) },
        { "yr::rmat4", "translate", "rmat4 (float, float, float)", ::yr::YRSA_62, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::rmat4", "translate", "rmat4 (const vec3 &)", ::yr::YRSA_63, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::rmat4", "scale", "rmat4 (float, float, float)", ::yr::YRSA_64, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::rmat4", "scale", "rmat4 (const vec3 &)", ::yr::YRSA_65, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::rmat4", "rotate", "rmat4 (const quat &)", ::yr::YRSA_66, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::rmat4", "rotate", "rmat4 (const vec3 &, float)", ::yr::YRSA_67, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::rmat4", "TRS", "rmat4 (const vec3 &, const quat &, const vec3 &)", ::yr::YRSA_68, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::rmat4", "iTRS", "rmat4 (const vec3 &, const quat &, const vec3 &)", ::yr::YRSA_69, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::rmat4", "TRHS", "rmat4 (const vec3 &, const quat &, const vec3 &, const vec3 &)", ::yr::YRSA_70, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::rmat4", "iTRHS", "rmat4 (const vec3 &, const quat &, const vec3 &, const vec3 &)", ::yr::YRSA_71, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::cmat4", "transpose", "cmat4 () const", ::yr::YRSA_72, uint8_t(0 | 0) },
        { "yr::cmat4", "det", "float () const", ::yr::YRSA_73, uint8_t(0 | 0) },
        { "yr::cmat4", "trace", "float () const", ::yr::YRSA_74, uint8_t(0 | 0) },
        { "yr::cmat4", "asTransposed", "const rmat4 &() const", ::yr::YRSA_75, uint8_t(0 | 0) },
        { "yr::cmat4", "translate", "cmat4 (float, float, float)", ::yr::YRSA_76, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::cmat4", "translate", "cmat4 (const vec3 &)", ::yr::YRSA_77, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::cmat4", "scale", "cmat4 (float, float, float)", ::yr::YRSA_78, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::cmat4", "scale", "cmat4 (const vec3 &)", ::yr::YRSA_79, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::cmat4", "rotate", "cmat4 (const quat &)", ::yr::YRSA_80, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::cmat4", "rotate", "cmat4 (const vec3 &, float)", ::yr::YRSA_81, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::cmat4", "TRS", "cmat4 (const vec3 &, const quat &, const vec3 &)", ::yr::YRSA_82, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::cmat4", "iTRS", "cmat4 (const vec3 &, const quat &, const vec3 &)", ::yr::YRSA_83, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::cmat4", "TRHS", "cmat4 (const vec3 &, const quat &, const vec3 &, const vec3 &)", ::yr::YRSA_84, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::cmat4", "iTRHS", "cmat4 (const vec3 &, const quat &, const vec3 &, const vec3 &)", ::yr::YRSA_85, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::rmat3", "transpose", "rmat3 () const", ::yr::YRSA_86, uint8_t(0 | 0) },
        { "yr::rmat3", "det", "float () const", ::yr::YRSA_87, uint8_t(0 | 0) },
        { "yr::rmat3", "trace", "float () const", ::yr::YRSA_88, uint8_t(0 | 0) },
        { "yr::rmat3", "asTransposed", "const cmat3 &() const", ::yr::YRSA_89, uint8_t(0 | 0) },
        { "yr::rmat3", "scale", "rmat3 (float, float, float)", ::yr::YRSA_90, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::rmat3", "scale", "rmat3 (const vec3 &)", ::yr::YRSA_91, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::rmat3", "rotate", "rmat3 (const quat &)", ::yr::YRSA_92, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::rmat3", "rotate", "rmat3 (const vec3 &, float)", ::yr::YRSA_93, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::rmat3", "translate2D", "rmat3 (float, float)", ::yr::YRSA_94, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::rmat3", "translate2D", "rmat3 (const vec2 &)", ::yr::YRSA_95, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::rmat3", "scale2D", "rmat3 (float, float)", ::yr::YRSA_96, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::rmat3", "scale2D", "rmat3 (const vec2 &)", ::yr::YRSA_97, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::rmat3", "rotate2D", "rmat3 (float)", ::yr::YRSA_98, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::rmat3", "rotate2D", "rmat3 (const complex &)", ::yr::YRSA_99, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::rmat3", "TRS2D", "rmat3 (const vec2 &, const complex &, const vec2 &)", ::yr::YRSA_100, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::rmat3", "TRS2D", "rmat3 (const vec2 &, float, const vec2 &)", ::yr::YRSA_101, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::rmat3", "iTRS2D", "rmat3 (const vec2 &, const complex &, const vec2 &)", ::yr::YRSA_102, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::rmat3", "iTRS2D", "rmat3 (const vec2 &, float, const vec2 &)", ::yr::YRSA_103, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::rmat3", "TRHS2D", "rmat3 (const vec2 &, const complex &, float, const vec2 &)", ::yr::YRSA_104, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::rmat3", "iTRHS2D", "rmat3 (const vec2 &, const complex &, float, const vec2 &)", ::yr::YRSA_105, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::cmat3", "transpose", "cmat3 () const", ::yr::YRSA_106, uint8_t(0 | 0) },
        { "yr::cmat3", "det", "float () const", ::yr::YRSA_107, uint8_t(0 | 0) },
        { "yr::cmat3", "trace", "float () const", ::yr::YRSA_108, uint8_t(0 | 0) },
        { "yr::cmat3", "asTransposed", "const rmat3 &() const", ::yr::YRSA_109, uint8_t(0 | 0) },
        { "yr::cmat3", "scale", "cmat3 (float, float, float)", ::yr::YRSA_110, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::cmat3", "scale", "cmat3 (const vec3 &)", ::yr::YRSA_111, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::cmat3", "rotate", "cmat3 (const quat &)", ::yr::YRSA_112, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::cmat3", "rotate", "cmat3 (const vec3 &, float)", ::yr::YRSA_113, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::cmat3", "translate2D", "cmat3 (float, float)", ::yr::YRSA_114, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::cmat3", "translate2D", "cmat3 (const vec2 &)", ::yr::YRSA_115, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::cmat3", "scale2D", "cmat3 (float, float)", ::yr::YRSA_116, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::cmat3", "scale2D", "cmat3 (const vec2 &)", ::yr::YRSA_117, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::cmat3", "rotate2D", "cmat3 (float)", ::yr::YRSA_118, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::cmat3", "rotate2D", "cmat3 (const complex &)", ::yr::YRSA_119, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::cmat3", "TRS2D", "cmat3 (const vec2 &, const complex &, const vec2 &)", ::yr::YRSA_120, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::cmat3", "TRS2D", "cmat3 (const vec2 &, float, const vec2 &)", ::yr::YRSA_121, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::cmat3", "iTRS2D", "cmat3 (const vec2 &, const complex &, const vec2 &)", ::yr::YRSA_122, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::cmat3", "iTRS2D", "cmat3 (const vec2 &, float, const vec2 &)", ::yr::YRSA_123, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::cmat3", "TRHS2D", "cmat3 (const vec2 &, const complex &, float, const vec2 &)", ::yr::YRSA_124, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::cmat3", "iTRHS2D", "cmat3 (const vec2 &, const complex &, float, const vec2 &)", ::yr::YRSA_125, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::quat", "dot", "float (const quat &) const", ::yr::YRSA_126, uint8_t(0 | 0) },
        { "yr::quat", "length2", "float () const", ::yr::YRSA_127, uint8_t(0 | 0) },
        { "yr::quat", "length", "float () const", ::yr::YRSA_128, uint8_t(0 | 0) },
        { "yr::quat", "normal", "quat () const", ::yr::YRSA_129, uint8_t(0 | 0) },
        { "yr::quat", "normalize", "void ()", ::yr::YRSA_130, uint8_t(0 | 0) },
        { "yr::quat", "conjugate", "quat () const", ::yr::YRSA_131, uint8_t(0 | 0) },
        { "yr::quat", "rotate", "vec4 (const vec4 &) const", ::yr::YRSA_132, uint8_t(0 | 0) },
        { "yr::quat", "rotate", "vec3 (const vec3 &) const", ::yr::YRSA_133, uint8_t(0 | 0) },
        { "yr::quat", "toRmat4", "rmat4 () const", ::yr::YRSA_134, uint8_t(0 | 0) },
        { "yr::quat", "toCmat4", "cmat4 () const", ::yr::YRSA_135, uint8_t(0 | 0) },
        { "yr::quat", "toRmat3", "rmat3 () const", ::yr::YRSA_136, uint8_t(0 | 0) },
        { "yr::quat", "toCmat3", "cmat3 () const", ::yr::YRSA_137, uint8_t(0 | 0) },
        { "yr::quat", "rotation", "quat (const vec3 &, float)", ::yr::YRSA_138, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::quat", "rotationByUnit", "quat (const vec3 &, float)", ::yr::YRSA_139, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::quat", "fromRotation", "quat (const rmat3 &)", ::yr::YRSA_140, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::quat", "fromRotation", "quat (const cmat3 &)", ::yr::YRSA_141, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::quat", "fromRotation", "quat (const rmat4 &)", ::yr::YRSA_142, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::quat", "fromRotation", "quat (const cmat4 &)", ::yr::YRSA_143, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::quat", "fromEuler", "quat (float, float, float, EulerOrder)", ::yr::YRSA_144, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "", "yr::nlerp", "quat (const quat &, const quat &, float)", ::yr::YRSA_145, uint8_t(0 | 0) },
        { "", "yr::slerp", "quat (const quat &, const quat &, float)", ::yr::YRSA_146, uint8_t(0 | 0) },
        { "yr::complex", "dot", "float (const complex &) const", ::yr::YRSA_147, uint8_t(0 | 0) },
        { "yr::complex", "length2", "float () const", ::yr::YRSA_148, uint8_t(0 | 0) },
        { "yr::complex", "length", "float () const", ::yr::YRSA_149, uint8_t(0 | 0) },
        { "yr::complex", "normal", "complex () const", ::yr::YRSA_150, uint8_t(0 | 0) },
        { "yr::complex", "normalize", "void ()", ::yr::YRSA_151, uint8_t(0 | 0) },
        { "yr::complex", "conjugate", "complex () const", ::yr::YRSA_152, uint8_t(0 | 0) },
        { "yr::complex", "angle", "float () const", ::yr::YRSA_153, uint8_t(0 | 0) },
        { "yr::complex", "rotate", "vec2 (const vec2 &) const", ::yr::YRSA_154, uint8_t(0 | 0) },
        { "yr::complex", "toRmat3", "rmat3 () const", ::yr::YRSA_155, uint8_t(0 | 0) },
        { "yr::complex", "toCmat3", "cmat3 () const", ::yr::YRSA_156, uint8_t(0 | 0) },
        { "yr::complex", "rotation", "complex (float)", ::yr::YRSA_157, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "", "yr::nlerp", "complex (const complex &, const complex &, float)", ::yr::YRSA_158, uint8_t(0 | 0) },
        { "", "yr::slerp", "complex (const complex &, const complex &, float)", ::yr::YRSA_159, uint8_t(0 | 0) },
        { "", "yr::transformPoint", "vec3 (const rmat4 &, const vec3 &)", ::yr::YRSA_160, uint8_t(0 | 0) },
        { "", "yr::transformPoint", "vec3 (const cmat4 &, const vec3 &)", ::yr::YRSA_161, uint8_t(0 | 0) },
        { "", "yr::transformDir", "vec3 (const rmat4 &, const vec3 &)", ::yr::YRSA_162, uint8_t(0 | 0) },
        { "", "yr::transformDir", "vec3 (const cmat4 &, const vec3 &)", ::yr::YRSA_163, uint8_t(0 | 0) },
        { "", "yr::transformPoint", "vec2 (const rmat3 &, const vec2 &)", ::yr::YRSA_164, uint8_t(0 | 0) },
        { "", "yr::transformPoint", "vec2 (const cmat3 &, const vec2 &)", ::yr::YRSA_165, uint8_t(0 | 0) },
        { "", "yr::transformDir", "vec2 (const rmat3 &, const vec2 &)", ::yr::YRSA_166, uint8_t(0 | 0) },
        { "", "yr::transformDir", "vec2 (const cmat3 &, const vec2 &)", ::yr::YRSA_167, uint8_t(0 | 0) },
        { "", "yr::srgbToLinear", "float (float)", ::yr::YRSA_168, uint8_t(0 | 0) },
        { "", "yr::linearToSrgb", "float (float)", ::yr::YRSA_169, uint8_t(0 | 0) },
    };
    }

    extern const ScriptApiModule YRS_API_math;
    const ScriptApiModule YRS_API_math = { "math", TYPES, 10, FIELDS, 2, FUNCTIONS, 170 };
}
