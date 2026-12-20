// 생성 파일(tools/yr_scripting --api, spec-51 JR4) — 고치지 말고 다시 생성하십시오(안내는 tools/yr_scripting/yr_scripting_api.h).
// 엔진 모듈 scene: 해석 단위가 부를 수 있는 타입·칸·함수와 연결 함수.
#include "../yr_script_api.h"
#include "../../core/yr_type_id.h"
#include "../../scene/yr_stage_scene.h"
#include "../../scene/yr_stage_scene2d.h"
#include "../../core/yr_transform.h"
#include "../../scene/yr_scene.h"

namespace yr {
    constexpr ::yr::ScriptThunk YRSA_0 = ::yr::scriptapi::Thunk<static_cast<bool (*)(::yr::Affine, ::yr::Affine)>(&::yr::coversAffine)>::get();
    constexpr ::yr::ScriptThunk YRSA_1 = ::yr::scriptapi::Thunk<static_cast<bool (*)(::yr::Affine)>(&::yr::isValidAffine)>::get();
    constexpr ::yr::ScriptThunk YRSA_2 = ::yr::scriptapi::Thunk<static_cast<bool (*)(::yr::Affine)>(&::yr::isShearingAffine)>::get();
    constexpr ::yr::ScriptThunk YRSA_3 = ::yr::scriptapi::Thunk<static_cast<bool (*)(::yr::Affine, ::yr::Affine)>(&::yr::isFeasibleParent)>::get();
    constexpr ::yr::ScriptThunk YRSA_4 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::Transform3D<>::*)()>(&::yr::Transform3D<>::makeGlobalRoot)>::get();
    constexpr ::yr::ScriptThunk YRSA_5 = ::yr::scriptapi::Thunk<static_cast<::yr::Transform3D<>::Vec (::yr::Transform3D<>::*)() const>(&::yr::Transform3D<>::getLocalPosition)>::get();
    constexpr ::yr::ScriptThunk YRSA_6 = ::yr::scriptapi::Thunk<static_cast<::yr::Transform3D<>::Rot (::yr::Transform3D<>::*)() const>(&::yr::Transform3D<>::getLocalRotation)>::get();
    constexpr ::yr::ScriptThunk YRSA_7 = ::yr::scriptapi::Thunk<static_cast<::yr::Transform3D<>::Vec (::yr::Transform3D<>::*)() const>(&::yr::Transform3D<>::getLocalScale)>::get();
    constexpr ::yr::ScriptThunk YRSA_8 = ::yr::scriptapi::Thunk<static_cast<::yr::Transform3D<>::Shear (::yr::Transform3D<>::*)() const>(&::yr::Transform3D<>::getLocalShear)>::get();
    constexpr ::yr::ScriptThunk YRSA_9 = ::yr::scriptapi::Thunk<static_cast<::yr::Transform3D<>::Vec (::yr::Transform3D<>::*)() const>(&::yr::Transform3D<>::getGlobalPosition)>::get();
    constexpr ::yr::ScriptThunk YRSA_10 = ::yr::scriptapi::Thunk<static_cast<::yr::Transform3D<>::Mat (::yr::Transform3D<>::*)() const>(&::yr::Transform3D<>::getGlobalTransform)>::get();
    constexpr ::yr::ScriptThunk YRSA_11 = ::yr::scriptapi::Thunk<static_cast<void (::yr::Transform3D<>::*)(const ::yr::Transform3D<>::Vec &)>(&::yr::Transform3D<>::setLocalPosition<>)>::get();
    constexpr ::yr::ScriptThunk YRSA_12 = ::yr::scriptapi::Thunk<static_cast<void (::yr::Transform3D<>::*)(const ::yr::Transform3D<>::Vec &)>(&::yr::Transform3D<>::addLocalPosition<>)>::get();
    constexpr ::yr::ScriptThunk YRSA_13 = ::yr::scriptapi::Thunk<static_cast<void (::yr::Transform3D<>::*)(const ::yr::Transform3D<>::Rot &)>(&::yr::Transform3D<>::setLocalRotation<>)>::get();
    constexpr ::yr::ScriptThunk YRSA_14 = ::yr::scriptapi::Thunk<static_cast<void (::yr::Transform3D<>::*)(const ::yr::Transform3D<>::Rot &)>(&::yr::Transform3D<>::addLocalRotation<>)>::get();
    constexpr ::yr::ScriptThunk YRSA_15 = ::yr::scriptapi::Thunk<static_cast<void (::yr::Transform3D<>::*)(const ::yr::Transform3D<>::Vec &)>(&::yr::Transform3D<>::setLocalScale<>)>::get();
    constexpr ::yr::ScriptThunk YRSA_16 = ::yr::scriptapi::Thunk<static_cast<void (::yr::Transform3D<>::*)(float)>(&::yr::Transform3D<>::setLocalUniformScale<>)>::get();
    constexpr ::yr::ScriptThunk YRSA_17 = ::yr::scriptapi::Thunk<static_cast<void (::yr::Transform3D<>::*)(const ::yr::Transform3D<>::Shear &)>(&::yr::Transform3D<>::setLocalShear<>)>::get();
    constexpr ::yr::ScriptThunk YRSA_18 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::Transform3D<>::*)(const ::yr::Transform3D<>::Vec &)>(&::yr::Transform3D<>::setGlobalPosition<>)>::get();
    constexpr ::yr::ScriptThunk YRSA_19 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::Transform3D<>::*)(const ::yr::Transform3D<>::Vec &)>(&::yr::Transform3D<>::addGlobalPosition<>)>::get();
    constexpr ::yr::ScriptThunk YRSA_20 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::Transform2D<>::*)()>(&::yr::Transform2D<>::makeGlobalRoot)>::get();
    constexpr ::yr::ScriptThunk YRSA_21 = ::yr::scriptapi::Thunk<static_cast<::yr::Transform2D<>::Vec (::yr::Transform2D<>::*)() const>(&::yr::Transform2D<>::getLocalPosition)>::get();
    constexpr ::yr::ScriptThunk YRSA_22 = ::yr::scriptapi::Thunk<static_cast<::yr::Transform2D<>::Rot (::yr::Transform2D<>::*)() const>(&::yr::Transform2D<>::getLocalRotation)>::get();
    constexpr ::yr::ScriptThunk YRSA_23 = ::yr::scriptapi::Thunk<static_cast<::yr::Transform2D<>::Vec (::yr::Transform2D<>::*)() const>(&::yr::Transform2D<>::getLocalScale)>::get();
    constexpr ::yr::ScriptThunk YRSA_24 = ::yr::scriptapi::Thunk<static_cast<::yr::Transform2D<>::Shear (::yr::Transform2D<>::*)() const>(&::yr::Transform2D<>::getLocalShear)>::get();
    constexpr ::yr::ScriptThunk YRSA_25 = ::yr::scriptapi::Thunk<static_cast<::yr::Transform2D<>::Vec (::yr::Transform2D<>::*)() const>(&::yr::Transform2D<>::getGlobalPosition)>::get();
    constexpr ::yr::ScriptThunk YRSA_26 = ::yr::scriptapi::Thunk<static_cast<::yr::Transform2D<>::Mat (::yr::Transform2D<>::*)() const>(&::yr::Transform2D<>::getGlobalTransform)>::get();
    constexpr ::yr::ScriptThunk YRSA_27 = ::yr::scriptapi::Thunk<static_cast<void (::yr::Transform2D<>::*)(const ::yr::Transform2D<>::Vec &)>(&::yr::Transform2D<>::setLocalPosition<>)>::get();
    constexpr ::yr::ScriptThunk YRSA_28 = ::yr::scriptapi::Thunk<static_cast<void (::yr::Transform2D<>::*)(const ::yr::Transform2D<>::Vec &)>(&::yr::Transform2D<>::addLocalPosition<>)>::get();
    constexpr ::yr::ScriptThunk YRSA_29 = ::yr::scriptapi::Thunk<static_cast<void (::yr::Transform2D<>::*)(const ::yr::Transform2D<>::Rot &)>(&::yr::Transform2D<>::setLocalRotation<>)>::get();
    constexpr ::yr::ScriptThunk YRSA_30 = ::yr::scriptapi::Thunk<static_cast<void (::yr::Transform2D<>::*)(const ::yr::Transform2D<>::Rot &)>(&::yr::Transform2D<>::addLocalRotation<>)>::get();
    constexpr ::yr::ScriptThunk YRSA_31 = ::yr::scriptapi::Thunk<static_cast<void (::yr::Transform2D<>::*)(const ::yr::Transform2D<>::Vec &)>(&::yr::Transform2D<>::setLocalScale<>)>::get();
    constexpr ::yr::ScriptThunk YRSA_32 = ::yr::scriptapi::Thunk<static_cast<void (::yr::Transform2D<>::*)(float)>(&::yr::Transform2D<>::setLocalUniformScale<>)>::get();
    constexpr ::yr::ScriptThunk YRSA_33 = ::yr::scriptapi::Thunk<static_cast<void (::yr::Transform2D<>::*)(const ::yr::Transform2D<>::Shear &)>(&::yr::Transform2D<>::setLocalShear<>)>::get();
    constexpr ::yr::ScriptThunk YRSA_34 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::Transform2D<>::*)(const ::yr::Transform2D<>::Vec &)>(&::yr::Transform2D<>::setGlobalPosition<>)>::get();
    constexpr ::yr::ScriptThunk YRSA_35 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::Transform2D<>::*)(const ::yr::Transform2D<>::Vec &)>(&::yr::Transform2D<>::addGlobalPosition<>)>::get();
    constexpr ::yr::ScriptThunk YRSA_36 = ::yr::scriptapi::Thunk<static_cast<void (::yr::TransformTap<3>::*)()>(&::yr::TransformTap<3>::detach)>::get();
    constexpr ::yr::ScriptThunk YRSA_37 = ::yr::scriptapi::Thunk<static_cast<::yr::TransformTap<3>::Mat (::yr::TransformTap<3>::*)() const>(&::yr::TransformTap<3>::getGlobalTransform)>::get();
    constexpr ::yr::ScriptThunk YRSA_38 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::TransformTap<3>::*)() const>(&::yr::TransformTap<3>::isDirty)>::get();
    constexpr ::yr::ScriptThunk YRSA_39 = ::yr::scriptapi::Thunk<static_cast<void (::yr::TransformTap<2>::*)()>(&::yr::TransformTap<2>::detach)>::get();
    constexpr ::yr::ScriptThunk YRSA_40 = ::yr::scriptapi::Thunk<static_cast<::yr::TransformTap<2>::Mat (::yr::TransformTap<2>::*)() const>(&::yr::TransformTap<2>::getGlobalTransform)>::get();
    constexpr ::yr::ScriptThunk YRSA_41 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::TransformTap<2>::*)() const>(&::yr::TransformTap<2>::isDirty)>::get();
    constexpr ::yr::ScriptThunk YRSA_42 = ::yr::scriptapi::Thunk<static_cast<::yr::ScenePass (*)(::yr::ViewSortOrder)>(&::yr::ScenePass::create)>::get();
    constexpr ::yr::ScriptThunk YRSA_43 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::ScenePass::*)() const>(&::yr::ScenePass::isValid)>::get();
    constexpr ::yr::ScriptThunk YRSA_44 = ::yr::scriptapi::Thunk<static_cast<uint32_t (::yr::ScenePass::*)() const>(&::yr::ScenePass::index)>::get();
    constexpr ::yr::ScriptThunk YRSA_45 = ::yr::scriptapi::Thunk<static_cast<::yr::ViewSortOrder (::yr::ScenePass::*)() const>(&::yr::ScenePass::sortOrder)>::get();
    constexpr ::yr::ScriptThunk YRSA_46 = ::yr::scriptapi::Thunk<static_cast<::yr::SceneBounds (::yr::RenderItem3DBase::*)() const>(&::yr::RenderItem3DBase::getLocalBoundsKind)>::get();
    constexpr ::yr::ScriptThunk YRSA_47 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::RenderItem3DBase::*)(::yr::SceneMotion)>(&::yr::RenderItem3DBase::setMotion)>::get();
    constexpr ::yr::ScriptThunk YRSA_48 = ::yr::scriptapi::Thunk<static_cast<::yr::SceneMotion (::yr::RenderItem3DBase::*)() const>(&::yr::RenderItem3DBase::getMotion)>::get();
    constexpr ::yr::ScriptThunk YRSA_49 = ::yr::scriptapi::Thunk<static_cast<void (::yr::RenderItem3DBase::*)(const ::yr::vec4 &)>(&::yr::RenderItem3DBase::setUserData)>::get();
    constexpr ::yr::ScriptThunk YRSA_50 = ::yr::scriptapi::Thunk<static_cast<const ::yr::vec4 & (::yr::RenderItem3DBase::*)() const>(&::yr::RenderItem3DBase::getUserData)>::get();
    constexpr ::yr::ScriptThunk YRSA_51 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::RenderItem3DBase::*)(const ::yr::vec3 &, const ::yr::vec3 &)>(&::yr::RenderItem3DBase::setRepresentativeColor)>::get();
    constexpr ::yr::ScriptThunk YRSA_52 = ::yr::scriptapi::Thunk<static_cast<void (::yr::RenderItem3DBase::*)(const ::yr::SceneGeometry &)>(&::yr::RenderItem3DBase::setGeometry)>::get();
    constexpr ::yr::ScriptThunk YRSA_53 = ::yr::scriptapi::Thunk<static_cast<const ::yr::SceneGeometry & (::yr::RenderItem3DBase::*)() const>(&::yr::RenderItem3DBase::getGeometry)>::get();
    constexpr ::yr::ScriptThunk YRSA_54 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::RenderItem3DBase::*)(::yr::ScenePass, bool)>(&::yr::RenderItem3DBase::setPassHidden)>::get();
    constexpr ::yr::ScriptThunk YRSA_55 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::RenderItem3DBase::*)(::yr::ScenePass) const>(&::yr::RenderItem3DBase::getPassHidden)>::get();
    constexpr ::yr::ScriptThunk YRSA_56 = ::yr::scriptapi::Thunk<static_cast<void (::yr::RenderItem3DBase::*)(float)>(&::yr::RenderItem3DBase::setSortBias)>::get();
    constexpr ::yr::ScriptThunk YRSA_57 = ::yr::scriptapi::Thunk<static_cast<float (::yr::RenderItem3DBase::*)() const>(&::yr::RenderItem3DBase::getSortBias)>::get();
    constexpr ::yr::ScriptThunk YRSA_58 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::SceneLightBase::*)(::yr::LightType)>(&::yr::SceneLightBase::setType)>::get();
    constexpr ::yr::ScriptThunk YRSA_59 = ::yr::scriptapi::Thunk<static_cast<::yr::LightType (::yr::SceneLightBase::*)() const>(&::yr::SceneLightBase::getType)>::get();
    constexpr ::yr::ScriptThunk YRSA_60 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::SceneLightBase::*)(const ::yr::vec3 &)>(&::yr::SceneLightBase::setColor)>::get();
    constexpr ::yr::ScriptThunk YRSA_61 = ::yr::scriptapi::Thunk<static_cast<::yr::vec3 (::yr::SceneLightBase::*)() const>(&::yr::SceneLightBase::getColor)>::get();
    constexpr ::yr::ScriptThunk YRSA_62 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::SceneLightBase::*)(float)>(&::yr::SceneLightBase::setIntensity)>::get();
    constexpr ::yr::ScriptThunk YRSA_63 = ::yr::scriptapi::Thunk<static_cast<float (::yr::SceneLightBase::*)() const>(&::yr::SceneLightBase::getIntensity)>::get();
    constexpr ::yr::ScriptThunk YRSA_64 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::SceneLightBase::*)(float)>(&::yr::SceneLightBase::setRange)>::get();
    constexpr ::yr::ScriptThunk YRSA_65 = ::yr::scriptapi::Thunk<static_cast<float (::yr::SceneLightBase::*)() const>(&::yr::SceneLightBase::getRange)>::get();
    constexpr ::yr::ScriptThunk YRSA_66 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::SceneLightBase::*)(float, float)>(&::yr::SceneLightBase::setSpotAngles)>::get();
    constexpr ::yr::ScriptThunk YRSA_67 = ::yr::scriptapi::Thunk<static_cast<float (::yr::SceneLightBase::*)() const>(&::yr::SceneLightBase::getInnerAngle)>::get();
    constexpr ::yr::ScriptThunk YRSA_68 = ::yr::scriptapi::Thunk<static_cast<float (::yr::SceneLightBase::*)() const>(&::yr::SceneLightBase::getOuterAngle)>::get();
    constexpr ::yr::ScriptThunk YRSA_69 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::SceneLightBase::*)(::yr::SceneMotion)>(&::yr::SceneLightBase::setMotion)>::get();
    constexpr ::yr::ScriptThunk YRSA_70 = ::yr::scriptapi::Thunk<static_cast<::yr::SceneMotion (::yr::SceneLightBase::*)() const>(&::yr::SceneLightBase::getMotion)>::get();
    constexpr ::yr::ScriptThunk YRSA_71 = ::yr::scriptapi::Thunk<static_cast<void (::yr::SceneLightBase::*)()>(&::yr::SceneLightBase::clearShadow)>::get();
    constexpr ::yr::ScriptThunk YRSA_72 = ::yr::scriptapi::Thunk<static_cast<void (::yr::SceneLightBase::*)(bool)>(&::yr::SceneLightBase::setRayShadow)>::get();
    constexpr ::yr::ScriptThunk YRSA_73 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::SceneLightBase::*)() const>(&::yr::SceneLightBase::hasRayShadow)>::get();
    constexpr ::yr::ScriptThunk YRSA_74 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::SceneLightBase::*)(::yr::LightContactShadow)>(&::yr::SceneLightBase::setContactShadow)>::get();
    constexpr ::yr::ScriptThunk YRSA_75 = ::yr::scriptapi::Thunk<static_cast<::yr::LightContactShadow (::yr::SceneLightBase::*)() const>(&::yr::SceneLightBase::getContactShadow)>::get();
    constexpr ::yr::ScriptThunk YRSA_76 = ::yr::scriptapi::Thunk<static_cast<uint32_t (::yr::SceneLightBase::*)() const>(&::yr::SceneLightBase::getShadowCount)>::get();
    constexpr ::yr::ScriptThunk YRSA_77 = ::yr::scriptapi::Thunk<static_cast<const ::yr::ShadowSlot & (::yr::SceneLightBase::*)(uint32_t) const>(&::yr::SceneLightBase::getShadowSlot)>::get();
    constexpr ::yr::ScriptThunk YRSA_78 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::SceneOccluderBase::*)(const ::yr::vec4 &, const ::yr::vec4 &)>(&::yr::SceneOccluderBase::setBox)>::get();
    constexpr ::yr::ScriptThunk YRSA_79 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::SceneOccluderBase::*)(const ::yr::vec4 &, const ::yr::vec2 &)>(&::yr::SceneOccluderBase::setQuad)>::get();
    constexpr ::yr::ScriptThunk YRSA_80 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::SceneOccluderBase::*)(const ::yr::vec4 &, float)>(&::yr::SceneOccluderBase::setSphere)>::get();
    constexpr ::yr::ScriptThunk YRSA_81 = ::yr::scriptapi::Thunk<static_cast<::yr::OccluderShape (::yr::SceneOccluderBase::*)() const>(&::yr::SceneOccluderBase::getShape)>::get();
    constexpr ::yr::ScriptThunk YRSA_82 = ::yr::scriptapi::Thunk<static_cast<::yr::vec4 (::yr::SceneOccluderBase::*)() const>(&::yr::SceneOccluderBase::getCenter)>::get();
    constexpr ::yr::ScriptThunk YRSA_83 = ::yr::scriptapi::Thunk<static_cast<::yr::vec4 (::yr::SceneOccluderBase::*)() const>(&::yr::SceneOccluderBase::getHalfExtent)>::get();
    constexpr ::yr::ScriptThunk YRSA_84 = ::yr::scriptapi::Thunk<static_cast<float (::yr::SceneOccluderBase::*)() const>(&::yr::SceneOccluderBase::getRadius)>::get();
    constexpr ::yr::ScriptThunk YRSA_85 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::SceneOccluderBase::*)(::yr::SceneMotion)>(&::yr::SceneOccluderBase::setMotion)>::get();
    constexpr ::yr::ScriptThunk YRSA_86 = ::yr::scriptapi::Thunk<static_cast<::yr::SceneMotion (::yr::SceneOccluderBase::*)() const>(&::yr::SceneOccluderBase::getMotion)>::get();
    constexpr ::yr::ScriptThunk YRSA_87 = ::yr::scriptapi::Thunk<static_cast<::yr::SceneBounds (::yr::Scene3DBase::*)() const>(&::yr::Scene3DBase::boundsKind)>::get();
    constexpr ::yr::ScriptThunk YRSA_88 = ::yr::scriptapi::Thunk<static_cast<const ::yr::ShaderResourceSet & (::yr::Scene3DBase::*)(::yr::SceneMotion) const>(&::yr::Scene3DBase::instanceSet)>::get();
    constexpr ::yr::ScriptThunk YRSA_89 = ::yr::scriptapi::Thunk<static_cast<void (::yr::Scene3DBase::*)(::yr::SceneMotion, uint32_t)>(&::yr::Scene3DBase::reserve)>::get();
    constexpr ::yr::ScriptThunk YRSA_90 = ::yr::scriptapi::Thunk<static_cast<const ::yr::StorageBuffer & (::yr::Scene3DBase::*)() const>(&::yr::Scene3DBase::instanceRecords)>::get();
    constexpr ::yr::ScriptThunk YRSA_91 = ::yr::scriptapi::Thunk<static_cast<uint32_t (::yr::Scene3DBase::*)(::yr::SceneMotion) const>(&::yr::Scene3DBase::instanceRecordBase)>::get();
    constexpr ::yr::ScriptThunk YRSA_92 = ::yr::scriptapi::Thunk<static_cast<void (::yr::Scene3DBase::*)(const ::yr::vec3 &, const ::yr::vec3 &)>(&::yr::Scene3DBase::setAmbient)>::get();
    constexpr ::yr::ScriptThunk YRSA_93 = ::yr::scriptapi::Thunk<static_cast<::yr::vec3 (::yr::Scene3DBase::*)() const>(&::yr::Scene3DBase::getAmbientSky)>::get();
    constexpr ::yr::ScriptThunk YRSA_94 = ::yr::scriptapi::Thunk<static_cast<::yr::vec3 (::yr::Scene3DBase::*)() const>(&::yr::Scene3DBase::getAmbientGround)>::get();
    constexpr ::yr::ScriptThunk YRSA_95 = ::yr::scriptapi::Thunk<static_cast<void (::yr::View3D::*)(float, float, float)>(&::yr::View3D::setPerspective)>::get();
    constexpr ::yr::ScriptThunk YRSA_96 = ::yr::scriptapi::Thunk<static_cast<void (::yr::View3D::*)(float, float, float)>(&::yr::View3D::setOrthographic)>::get();
    constexpr ::yr::ScriptThunk YRSA_97 = ::yr::scriptapi::Thunk<static_cast<void (::yr::View3D::*)(const ::yr::cmat4 &)>(&::yr::View3D::setProjectionMatrix)>::get();
    constexpr ::yr::ScriptThunk YRSA_98 = ::yr::scriptapi::Thunk<static_cast<void (::yr::View3D::*)(bool)>(&::yr::View3D::setEnabled)>::get();
    constexpr ::yr::ScriptThunk YRSA_99 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::View3D::*)() const>(&::yr::View3D::isEnabled)>::get();
    constexpr ::yr::ScriptThunk YRSA_100 = ::yr::scriptapi::Thunk<static_cast<void (::yr::View3D::*)(::yr::ViewSortMode, const ::yr::vec3 &)>(&::yr::View3D::setSortMode)>::get();
    constexpr ::yr::ScriptThunk YRSA_101 = ::yr::scriptapi::Thunk<static_cast<::yr::ViewSortMode (::yr::View3D::*)() const>(&::yr::View3D::getSortMode)>::get();
    constexpr ::yr::ScriptThunk YRSA_102 = ::yr::scriptapi::Thunk<static_cast<void (::yr::View3D::*)(float)>(&::yr::View3D::setExposure)>::get();
    constexpr ::yr::ScriptThunk YRSA_103 = ::yr::scriptapi::Thunk<static_cast<float (::yr::View3D::*)() const>(&::yr::View3D::getExposure)>::get();
    constexpr ::yr::ScriptThunk YRSA_104 = ::yr::scriptapi::Thunk<static_cast<void (::yr::View3D::*)(::yr::ToneMapCurve)>(&::yr::View3D::setToneMapCurve)>::get();
    constexpr ::yr::ScriptThunk YRSA_105 = ::yr::scriptapi::Thunk<static_cast<::yr::ToneMapCurve (::yr::View3D::*)() const>(&::yr::View3D::getToneMapCurve)>::get();
    constexpr ::yr::ScriptThunk YRSA_106 = ::yr::scriptapi::Thunk<static_cast<void (::yr::View3D::*)()>(&::yr::View3D::cutHistory)>::get();
    constexpr ::yr::ScriptThunk YRSA_107 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::View3D::*)(bool, uint32_t)>(&::yr::View3D::setJitter)>::get();
    constexpr ::yr::ScriptThunk YRSA_108 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::View3D::*)() const>(&::yr::View3D::isJitterOn)>::get();
    constexpr ::yr::ScriptThunk YRSA_109 = ::yr::scriptapi::Thunk<static_cast<uint32_t (::yr::View3D::*)() const>(&::yr::View3D::jitterSamples)>::get();
    constexpr ::yr::ScriptThunk YRSA_110 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::View3D::*)() const>(&::yr::View3D::isHistoryCut)>::get();
    constexpr ::yr::ScriptThunk YRSA_111 = ::yr::scriptapi::Thunk<static_cast<uint32_t (::yr::View3D::*)() const>(&::yr::View3D::maxTargetSamples)>::get();
    constexpr ::yr::ScriptThunk YRSA_112 = ::yr::scriptapi::Thunk<static_cast<const ::yr::Texture & (::yr::View3D::*)() const>(&::yr::View3D::getShadowAtlas)>::get();
    constexpr ::yr::ScriptThunk YRSA_113 = ::yr::scriptapi::Thunk<static_cast<void (::yr::View3D::*)(bool)>(&::yr::View3D::setLightsEnabled)>::get();
    constexpr ::yr::ScriptThunk YRSA_114 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::View3D::*)() const>(&::yr::View3D::areLightsEnabled)>::get();
    constexpr ::yr::ScriptThunk YRSA_115 = ::yr::scriptapi::Thunk<static_cast<void (::yr::View3D::*)(bool)>(&::yr::View3D::setOcclusionEnabled)>::get();
    constexpr ::yr::ScriptThunk YRSA_116 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::View3D::*)() const>(&::yr::View3D::isOcclusionEnabled)>::get();
    constexpr ::yr::ScriptThunk YRSA_117 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::View3D::*)(uint32_t, uint32_t)>(&::yr::View3D::setOcclusionResolution)>::get();
    constexpr ::yr::ScriptThunk YRSA_118 = ::yr::scriptapi::Thunk<static_cast<uint32_t (::yr::View3D::*)() const>(&::yr::View3D::getOcclusionWidth)>::get();
    constexpr ::yr::ScriptThunk YRSA_119 = ::yr::scriptapi::Thunk<static_cast<uint32_t (::yr::View3D::*)() const>(&::yr::View3D::getOcclusionHeight)>::get();
    constexpr ::yr::ScriptThunk YRSA_120 = ::yr::scriptapi::Thunk<static_cast<void (::yr::View3D::*)(uint32_t)>(&::yr::View3D::setOcclusionBudget)>::get();
    constexpr ::yr::ScriptThunk YRSA_121 = ::yr::scriptapi::Thunk<static_cast<uint32_t (::yr::View3D::*)() const>(&::yr::View3D::getOcclusionBudget)>::get();
    constexpr ::yr::ScriptThunk YRSA_122 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::View3D::*)(float)>(&::yr::View3D::setOcclusionMinSize)>::get();
    constexpr ::yr::ScriptThunk YRSA_123 = ::yr::scriptapi::Thunk<static_cast<float (::yr::View3D::*)() const>(&::yr::View3D::getOcclusionMinSize)>::get();
    constexpr ::yr::ScriptThunk YRSA_124 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::View3D::*)(bool)>(&::yr::View3D::setLightClustersEnabled)>::get();
    constexpr ::yr::ScriptThunk YRSA_125 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::View3D::*)() const>(&::yr::View3D::areLightClustersEnabled)>::get();
    constexpr ::yr::ScriptThunk YRSA_126 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::View3D::*)(uint32_t, uint32_t, float, float)>(&::yr::View3D::setLightClusterGrid)>::get();
    constexpr ::yr::ScriptThunk YRSA_127 = ::yr::scriptapi::Thunk<static_cast<uint32_t (::yr::View3D::*)() const>(&::yr::View3D::getLightClusterTileSize)>::get();
    constexpr ::yr::ScriptThunk YRSA_128 = ::yr::scriptapi::Thunk<static_cast<uint32_t (::yr::View3D::*)() const>(&::yr::View3D::getLightClusterSlices)>::get();
    constexpr ::yr::ScriptThunk YRSA_129 = ::yr::scriptapi::Thunk<static_cast<float (::yr::View3D::*)() const>(&::yr::View3D::getLightClusterNear)>::get();
    constexpr ::yr::ScriptThunk YRSA_130 = ::yr::scriptapi::Thunk<static_cast<float (::yr::View3D::*)() const>(&::yr::View3D::getLightClusterFar)>::get();
    constexpr ::yr::ScriptThunk YRSA_131 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::View3D::*)(uint32_t, uint32_t)>(&::yr::View3D::setLightClusterLimits)>::get();
    constexpr ::yr::ScriptThunk YRSA_132 = ::yr::scriptapi::Thunk<static_cast<uint32_t (::yr::View3D::*)() const>(&::yr::View3D::getLightClusterSceneLimit)>::get();
    constexpr ::yr::ScriptThunk YRSA_133 = ::yr::scriptapi::Thunk<static_cast<uint32_t (::yr::View3D::*)() const>(&::yr::View3D::getLightClusterMax)>::get();
    constexpr ::yr::ScriptThunk YRSA_134 = ::yr::scriptapi::Thunk<static_cast<uint32_t (::yr::View3D::*)() const>(&::yr::View3D::sceneCount)>::get();
    constexpr ::yr::ScriptThunk YRSA_135 = ::yr::scriptapi::Thunk<static_cast<const ::yr::SceneLightBlock & (::yr::View3D::*)(uint32_t) const>(&::yr::View3D::visibleLights)>::get();
    constexpr ::yr::ScriptThunk YRSA_136 = ::yr::scriptapi::Thunk<static_cast<const ::yr::ShaderResourceSet & (::yr::View3D::*)() const>(&::yr::View3D::viewSet)>::get();
    constexpr ::yr::ScriptThunk YRSA_137 = ::yr::scriptapi::Thunk<static_cast<const ::yr::ShaderResourceSet & (::yr::View3D::*)() const>(&::yr::View3D::lightClusterViewSet)>::get();
    constexpr ::yr::ScriptThunk YRSA_138 = ::yr::scriptapi::Thunk<static_cast<const ::yr::ShaderResourceSet & (::yr::View3D::*)(uint32_t) const>(&::yr::View3D::rayQueryViewSet)>::get();
    constexpr ::yr::ScriptThunk YRSA_139 = ::yr::scriptapi::Thunk<static_cast<const ::yr::ShaderResourceSet & (::yr::View3D::*)() const>(&::yr::View3D::probeViewSet)>::get();
    constexpr ::yr::ScriptThunk YRSA_140 = ::yr::scriptapi::Thunk<static_cast<const ::yr::ShaderResourceSet & (::yr::View3D::*)() const>(&::yr::View3D::rayShadowMaskViewSet)>::get();
    constexpr ::yr::ScriptThunk YRSA_141 = ::yr::scriptapi::Thunk<static_cast<const ::yr::ShaderResourceSet & (::yr::View3D::*)() const>(&::yr::View3D::rayShadowMaskClusterViewSet)>::get();
    constexpr ::yr::ScriptThunk YRSA_142 = ::yr::scriptapi::Thunk<static_cast<const ::yr::ShaderResourceSet & (::yr::View3D::*)() const>(&::yr::View3D::probeRayShadowMaskViewSet)>::get();
    constexpr ::yr::ScriptThunk YRSA_143 = ::yr::scriptapi::Thunk<static_cast<const ::yr::AccelerationStructure & (::yr::SceneAccelBuilder::*)() const>(&::yr::SceneAccelBuilder::topLevel)>::get();
    constexpr ::yr::ScriptThunk YRSA_144 = ::yr::scriptapi::Thunk<static_cast<void (::yr::SceneAccelBuilder::*)(::yr::SceneGeometryAccess)>(&::yr::SceneAccelBuilder::setGeometryAccess)>::get();
    constexpr ::yr::ScriptThunk YRSA_145 = ::yr::scriptapi::Thunk<static_cast<::yr::SceneGeometryAccess (::yr::SceneAccelBuilder::*)() const>(&::yr::SceneAccelBuilder::getGeometryAccess)>::get();
    constexpr ::yr::ScriptThunk YRSA_146 = ::yr::scriptapi::Thunk<static_cast<const ::yr::StorageBuffer & (::yr::SceneAccelBuilder::*)() const>(&::yr::SceneAccelBuilder::geometryPool)>::get();
    constexpr ::yr::ScriptThunk YRSA_147 = ::yr::scriptapi::Thunk<static_cast<const ::yr::StorageBuffer & (::yr::SceneAccelBuilder::*)() const>(&::yr::SceneAccelBuilder::geometryTable)>::get();
    constexpr ::yr::ScriptThunk YRSA_148 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::SceneLight2DBase::*)(::yr::LightType)>(&::yr::SceneLight2DBase::setType)>::get();
    constexpr ::yr::ScriptThunk YRSA_149 = ::yr::scriptapi::Thunk<static_cast<::yr::LightType (::yr::SceneLight2DBase::*)() const>(&::yr::SceneLight2DBase::getType)>::get();
    constexpr ::yr::ScriptThunk YRSA_150 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::SceneLight2DBase::*)(const ::yr::vec3 &)>(&::yr::SceneLight2DBase::setColor)>::get();
    constexpr ::yr::ScriptThunk YRSA_151 = ::yr::scriptapi::Thunk<static_cast<const ::yr::vec3 & (::yr::SceneLight2DBase::*)() const>(&::yr::SceneLight2DBase::getColor)>::get();
    constexpr ::yr::ScriptThunk YRSA_152 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::SceneLight2DBase::*)(float)>(&::yr::SceneLight2DBase::setIntensity)>::get();
    constexpr ::yr::ScriptThunk YRSA_153 = ::yr::scriptapi::Thunk<static_cast<float (::yr::SceneLight2DBase::*)() const>(&::yr::SceneLight2DBase::getIntensity)>::get();
    constexpr ::yr::ScriptThunk YRSA_154 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::SceneLight2DBase::*)(float)>(&::yr::SceneLight2DBase::setRange)>::get();
    constexpr ::yr::ScriptThunk YRSA_155 = ::yr::scriptapi::Thunk<static_cast<float (::yr::SceneLight2DBase::*)() const>(&::yr::SceneLight2DBase::getRange)>::get();
    constexpr ::yr::ScriptThunk YRSA_156 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::SceneLight2DBase::*)(float)>(&::yr::SceneLight2DBase::setHeight)>::get();
    constexpr ::yr::ScriptThunk YRSA_157 = ::yr::scriptapi::Thunk<static_cast<float (::yr::SceneLight2DBase::*)() const>(&::yr::SceneLight2DBase::getHeight)>::get();
    constexpr ::yr::ScriptThunk YRSA_158 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::SceneLight2DBase::*)(float, float)>(&::yr::SceneLight2DBase::setSpotAngles)>::get();
    constexpr ::yr::ScriptThunk YRSA_159 = ::yr::scriptapi::Thunk<static_cast<float (::yr::SceneLight2DBase::*)() const>(&::yr::SceneLight2DBase::getInnerAngle)>::get();
    constexpr ::yr::ScriptThunk YRSA_160 = ::yr::scriptapi::Thunk<static_cast<float (::yr::SceneLight2DBase::*)() const>(&::yr::SceneLight2DBase::getOuterAngle)>::get();
    constexpr ::yr::ScriptThunk YRSA_161 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::SceneLight2DBase::*)(float)>(&::yr::SceneLight2DBase::setElevation)>::get();
    constexpr ::yr::ScriptThunk YRSA_162 = ::yr::scriptapi::Thunk<static_cast<float (::yr::SceneLight2DBase::*)() const>(&::yr::SceneLight2DBase::getElevation)>::get();
    constexpr ::yr::ScriptThunk YRSA_163 = ::yr::scriptapi::Thunk<static_cast<void (::yr::SceneLight2DBase::*)(bool)>(&::yr::SceneLight2DBase::setCastShadow)>::get();
    constexpr ::yr::ScriptThunk YRSA_164 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::SceneLight2DBase::*)(float)>(&::yr::SceneLight2DBase::setSourceRadius)>::get();
    constexpr ::yr::ScriptThunk YRSA_165 = ::yr::scriptapi::Thunk<static_cast<float (::yr::SceneLight2DBase::*)() const>(&::yr::SceneLight2DBase::getSourceRadius)>::get();
    constexpr ::yr::ScriptThunk YRSA_166 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::SceneLight2DBase::*)() const>(&::yr::SceneLight2DBase::getCastShadow)>::get();
    constexpr ::yr::ScriptThunk YRSA_167 = ::yr::scriptapi::Thunk<static_cast<::yr::SceneBounds2D (::yr::RenderItem2DBase::*)() const>(&::yr::RenderItem2DBase::getLocalBoundsKind)>::get();
    constexpr ::yr::ScriptThunk YRSA_168 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::RenderItem2DBase::*)(::yr::SceneMotion)>(&::yr::RenderItem2DBase::setMotion)>::get();
    constexpr ::yr::ScriptThunk YRSA_169 = ::yr::scriptapi::Thunk<static_cast<::yr::SceneMotion (::yr::RenderItem2DBase::*)() const>(&::yr::RenderItem2DBase::getMotion)>::get();
    constexpr ::yr::ScriptThunk YRSA_170 = ::yr::scriptapi::Thunk<static_cast<void (::yr::RenderItem2DBase::*)(const ::yr::vec4 &)>(&::yr::RenderItem2DBase::setUserData)>::get();
    constexpr ::yr::ScriptThunk YRSA_171 = ::yr::scriptapi::Thunk<static_cast<const ::yr::vec4 & (::yr::RenderItem2DBase::*)() const>(&::yr::RenderItem2DBase::getUserData)>::get();
    constexpr ::yr::ScriptThunk YRSA_172 = ::yr::scriptapi::Thunk<static_cast<void (::yr::RenderItem2DBase::*)(const ::yr::SceneGeometry &)>(&::yr::RenderItem2DBase::setGeometry)>::get();
    constexpr ::yr::ScriptThunk YRSA_173 = ::yr::scriptapi::Thunk<static_cast<const ::yr::SceneGeometry & (::yr::RenderItem2DBase::*)() const>(&::yr::RenderItem2DBase::getGeometry)>::get();
    constexpr ::yr::ScriptThunk YRSA_174 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::RenderItem2DBase::*)(::yr::ScenePass, bool)>(&::yr::RenderItem2DBase::setPassHidden)>::get();
    constexpr ::yr::ScriptThunk YRSA_175 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::RenderItem2DBase::*)(::yr::ScenePass) const>(&::yr::RenderItem2DBase::getPassHidden)>::get();
    constexpr ::yr::ScriptThunk YRSA_176 = ::yr::scriptapi::Thunk<static_cast<void (::yr::RenderItem2DBase::*)(float)>(&::yr::RenderItem2DBase::setSortBias)>::get();
    constexpr ::yr::ScriptThunk YRSA_177 = ::yr::scriptapi::Thunk<static_cast<float (::yr::RenderItem2DBase::*)() const>(&::yr::RenderItem2DBase::getSortBias)>::get();
    constexpr ::yr::ScriptThunk YRSA_178 = ::yr::scriptapi::Thunk<static_cast<void (::yr::RenderItem2DBase::*)(int32_t, int32_t, uint32_t, uint32_t)>(&::yr::RenderItem2DBase::setScissorRect)>::get();
    constexpr ::yr::ScriptThunk YRSA_179 = ::yr::scriptapi::Thunk<static_cast<void (::yr::RenderItem2DBase::*)()>(&::yr::RenderItem2DBase::clearScissorRect)>::get();
    constexpr ::yr::ScriptThunk YRSA_180 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::RenderItem2DBase::*)() const>(&::yr::RenderItem2DBase::hasScissorRect)>::get();
    constexpr ::yr::ScriptThunk YRSA_181 = ::yr::scriptapi::Thunk<static_cast<::yr::ScissorRect2D (::yr::RenderItem2DBase::*)() const>(&::yr::RenderItem2DBase::getScissorRect)>::get();
    constexpr ::yr::ScriptThunk YRSA_182 = ::yr::scriptapi::Thunk<static_cast<::yr::SceneBounds2D (::yr::Scene2DBase::*)() const>(&::yr::Scene2DBase::boundsKind)>::get();
    constexpr ::yr::ScriptThunk YRSA_183 = ::yr::scriptapi::Thunk<static_cast<const ::yr::ShaderResourceSet & (::yr::Scene2DBase::*)(::yr::SceneMotion) const>(&::yr::Scene2DBase::instanceSet)>::get();
    constexpr ::yr::ScriptThunk YRSA_184 = ::yr::scriptapi::Thunk<static_cast<void (::yr::Scene2DBase::*)(::yr::SceneMotion, uint32_t)>(&::yr::Scene2DBase::reserve)>::get();
    constexpr ::yr::ScriptThunk YRSA_185 = ::yr::scriptapi::Thunk<static_cast<void (::yr::ShadowAtlas::*)()>(&::yr::ShadowAtlas::clearTarget)>::get();
    constexpr ::yr::ScriptThunk YRSA_186 = ::yr::scriptapi::Thunk<static_cast<uint32_t (::yr::ShadowAtlas::*)() const>(&::yr::ShadowAtlas::viewCount)>::get();
    constexpr ::yr::ScriptThunk YRSA_187 = ::yr::scriptapi::Thunk<static_cast<void (::yr::View2D::*)(bool)>(&::yr::View2D::setEnabled)>::get();
    constexpr ::yr::ScriptThunk YRSA_188 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::View2D::*)() const>(&::yr::View2D::isEnabled)>::get();
    constexpr ::yr::ScriptThunk YRSA_189 = ::yr::scriptapi::Thunk<static_cast<void (::yr::View2D::*)(::yr::ViewSortMode2D, const ::yr::vec2 &)>(&::yr::View2D::setSortMode)>::get();
    constexpr ::yr::ScriptThunk YRSA_190 = ::yr::scriptapi::Thunk<static_cast<::yr::ViewSortMode2D (::yr::View2D::*)() const>(&::yr::View2D::getSortMode)>::get();
    constexpr ::yr::ScriptThunk YRSA_191 = ::yr::scriptapi::Thunk<static_cast<uint32_t (::yr::View2D::*)() const>(&::yr::View2D::sceneCount)>::get();
    constexpr ::yr::ScriptThunk YRSA_192 = ::yr::scriptapi::Thunk<static_cast<uint32_t (::yr::View2D::*)() const>(&::yr::View2D::scissorCulledCount)>::get();
    constexpr ::yr::ScriptThunk YRSA_193 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::View2D::*)(float)>(&::yr::View2D::setHeightMargin)>::get();
    constexpr ::yr::ScriptThunk YRSA_194 = ::yr::scriptapi::Thunk<static_cast<float (::yr::View2D::*)() const>(&::yr::View2D::getHeightMargin)>::get();
    constexpr ::yr::ScriptThunk YRSA_195 = ::yr::scriptapi::Thunk<static_cast<const ::yr::ShaderResourceSet & (::yr::View2D::*)() const>(&::yr::View2D::viewSet)>::get();
    constexpr ::yr::ScriptThunk YRSA_196 = ::yr::scriptapi::Thunk<static_cast<bool (*)(::yr::StringView)>(&::yr::BuiltinShape::isReserved)>::get();
    constexpr ::yr::ScriptThunk YRSA_197 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::StageCamera::*)(::yr::View3D &) const>(&::yr::StageCamera::applyTo)>::get();
    constexpr ::yr::ScriptThunk YRSA_198 = ::yr::scriptapi::Thunk<static_cast<void (::yr::Material2DRef::*)()>(&::yr::Material2DRef::reset)>::get();
    constexpr ::yr::ScriptThunk YRSA_199 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::StageDraw2D::*)() const>(&::yr::StageDraw2D::hasScissor)>::get();
    constexpr ::yr::ScriptThunk YRSA_200 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::StageDraw2D::*)(::yr::RenderItem2DBase &) const>(&::yr::StageDraw2D::applyTo)>::get();
    constexpr ::yr::ScriptThunk YRSA_201 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::StageCamera2D::*)(::yr::View2D &) const>(&::yr::StageCamera2D::applyTo)>::get();
    constexpr ::yr::ScriptThunk YRSA_202 = ::yr::scriptapi::Thunk<static_cast<void (::yr::StageCamera2D::*)()>(&::yr::StageCamera2D::bindFollow)>::get();
    constexpr ::yr::ScriptThunk YRSA_203 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::StageScene2DContext::*)() const>(&::yr::StageScene2DContext::editing)>::get();
}

namespace yr {
    namespace {
    const ::yr::ScriptApiType TYPES[] = {
        { "yr::Affine", "enum", "", sizeof(::yr::Affine), alignof(::yr::Affine), ::yr::scriptapi::TypeOf<::yr::Affine>::ops(), &::yr::typeId<::yr::Affine>, ::yr::scriptapi::TypeOf<::yr::Affine>::flags(false) },
        { "yr::Transform3D<>::Vec", "alias", "vec3", sizeof(::yr::Transform3D<>::Vec), alignof(::yr::Transform3D<>::Vec), ::yr::scriptapi::TypeOf<::yr::Transform3D<>::Vec>::ops(), &::yr::typeId<::yr::Transform3D<>::Vec>, ::yr::scriptapi::TypeOf<::yr::Transform3D<>::Vec>::flags(false) },
        { "yr::Transform3D<>::Rot", "alias", "quat", sizeof(::yr::Transform3D<>::Rot), alignof(::yr::Transform3D<>::Rot), ::yr::scriptapi::TypeOf<::yr::Transform3D<>::Rot>::ops(), &::yr::typeId<::yr::Transform3D<>::Rot>, ::yr::scriptapi::TypeOf<::yr::Transform3D<>::Rot>::flags(false) },
        { "yr::Transform3D<>::Shear", "alias", "vec3", sizeof(::yr::Transform3D<>::Shear), alignof(::yr::Transform3D<>::Shear), ::yr::scriptapi::TypeOf<::yr::Transform3D<>::Shear>::ops(), &::yr::typeId<::yr::Transform3D<>::Shear>, ::yr::scriptapi::TypeOf<::yr::Transform3D<>::Shear>::flags(false) },
        { "yr::Transform3D<>::Mat", "alias", "cmat4", sizeof(::yr::Transform3D<>::Mat), alignof(::yr::Transform3D<>::Mat), ::yr::scriptapi::TypeOf<::yr::Transform3D<>::Mat>::ops(), &::yr::typeId<::yr::Transform3D<>::Mat>, ::yr::scriptapi::TypeOf<::yr::Transform3D<>::Mat>::flags(false) },
        { "yr::Transform2D<>::Vec", "alias", "vec2", sizeof(::yr::Transform2D<>::Vec), alignof(::yr::Transform2D<>::Vec), ::yr::scriptapi::TypeOf<::yr::Transform2D<>::Vec>::ops(), &::yr::typeId<::yr::Transform2D<>::Vec>, ::yr::scriptapi::TypeOf<::yr::Transform2D<>::Vec>::flags(false) },
        { "yr::Transform2D<>::Rot", "alias", "complex", sizeof(::yr::Transform2D<>::Rot), alignof(::yr::Transform2D<>::Rot), ::yr::scriptapi::TypeOf<::yr::Transform2D<>::Rot>::ops(), &::yr::typeId<::yr::Transform2D<>::Rot>, ::yr::scriptapi::TypeOf<::yr::Transform2D<>::Rot>::flags(false) },
        { "yr::Transform2D<>::Shear", "alias", "float", sizeof(::yr::Transform2D<>::Shear), alignof(::yr::Transform2D<>::Shear), ::yr::scriptapi::TypeOf<::yr::Transform2D<>::Shear>::ops(), &::yr::typeId<::yr::Transform2D<>::Shear>, ::yr::scriptapi::TypeOf<::yr::Transform2D<>::Shear>::flags(false) },
        { "yr::Transform2D<>::Mat", "alias", "cmat3", sizeof(::yr::Transform2D<>::Mat), alignof(::yr::Transform2D<>::Mat), ::yr::scriptapi::TypeOf<::yr::Transform2D<>::Mat>::ops(), &::yr::typeId<::yr::Transform2D<>::Mat>, ::yr::scriptapi::TypeOf<::yr::Transform2D<>::Mat>::flags(false) },
        { "yr::TransformTap<3>::Mat", "alias", "cmat4", sizeof(::yr::TransformTap<3>::Mat), alignof(::yr::TransformTap<3>::Mat), ::yr::scriptapi::TypeOf<::yr::TransformTap<3>::Mat>::ops(), &::yr::typeId<::yr::TransformTap<3>::Mat>, ::yr::scriptapi::TypeOf<::yr::TransformTap<3>::Mat>::flags(false) },
        { "yr::TransformTap<2>::Mat", "alias", "cmat3", sizeof(::yr::TransformTap<2>::Mat), alignof(::yr::TransformTap<2>::Mat), ::yr::scriptapi::TypeOf<::yr::TransformTap<2>::Mat>::ops(), &::yr::typeId<::yr::TransformTap<2>::Mat>, ::yr::scriptapi::TypeOf<::yr::TransformTap<2>::Mat>::flags(false) },
        { "yr::Scene3DBase", "class", "", sizeof(::yr::Scene3DBase), alignof(::yr::Scene3DBase), ::yr::scriptapi::TypeOf<::yr::Scene3DBase>::ops(), &::yr::typeId<::yr::Scene3DBase>, ::yr::scriptapi::TypeOf<::yr::Scene3DBase>::flags(false) },
        { "yr::View3D", "class", "", sizeof(::yr::View3D), alignof(::yr::View3D), ::yr::scriptapi::TypeOf<::yr::View3D>::ops(), &::yr::typeId<::yr::View3D>, ::yr::scriptapi::TypeOf<::yr::View3D>::flags(false) },
        { "yr::SceneAccelBuilder", "class", "", sizeof(::yr::SceneAccelBuilder), alignof(::yr::SceneAccelBuilder), ::yr::scriptapi::TypeOf<::yr::SceneAccelBuilder>::ops(), &::yr::typeId<::yr::SceneAccelBuilder>, ::yr::scriptapi::TypeOf<::yr::SceneAccelBuilder>::flags(false) },
        { "yr::LitScreenSpace", "enum", "", sizeof(::yr::LitScreenSpace), alignof(::yr::LitScreenSpace), ::yr::scriptapi::TypeOf<::yr::LitScreenSpace>::ops(), &::yr::typeId<::yr::LitScreenSpace>, ::yr::scriptapi::TypeOf<::yr::LitScreenSpace>::flags(false) },
        { "yr::SceneMotion", "enum", "", sizeof(::yr::SceneMotion), alignof(::yr::SceneMotion), ::yr::scriptapi::TypeOf<::yr::SceneMotion>::ops(), &::yr::typeId<::yr::SceneMotion>, ::yr::scriptapi::TypeOf<::yr::SceneMotion>::flags(false) },
        { "yr::SceneBounds", "enum", "", sizeof(::yr::SceneBounds), alignof(::yr::SceneBounds), ::yr::scriptapi::TypeOf<::yr::SceneBounds>::ops(), &::yr::typeId<::yr::SceneBounds>, ::yr::scriptapi::TypeOf<::yr::SceneBounds>::flags(false) },
        { "yr::SceneInstanceData", "struct", "", sizeof(::yr::SceneInstanceData), alignof(::yr::SceneInstanceData), ::yr::scriptapi::TypeOf<::yr::SceneInstanceData>::ops(), &::yr::typeId<::yr::SceneInstanceData>, ::yr::scriptapi::TypeOf<::yr::SceneInstanceData>::flags(false) },
        { "yr::ToneMapCurve", "enum", "", sizeof(::yr::ToneMapCurve), alignof(::yr::ToneMapCurve), ::yr::scriptapi::TypeOf<::yr::ToneMapCurve>::ops(), &::yr::typeId<::yr::ToneMapCurve>, ::yr::scriptapi::TypeOf<::yr::ToneMapCurve>::flags(false) },
        { "yr::SceneViewData", "struct", "", sizeof(::yr::SceneViewData), alignof(::yr::SceneViewData), ::yr::scriptapi::TypeOf<::yr::SceneViewData>::ops(), &::yr::typeId<::yr::SceneViewData>, ::yr::scriptapi::TypeOf<::yr::SceneViewData>::flags(false) },
        { "yr::LightType", "enum", "", sizeof(::yr::LightType), alignof(::yr::LightType), ::yr::scriptapi::TypeOf<::yr::LightType>::ops(), &::yr::typeId<::yr::LightType>, ::yr::scriptapi::TypeOf<::yr::LightType>::flags(false) },
        { "yr::LightContactShadow", "enum", "", sizeof(::yr::LightContactShadow), alignof(::yr::LightContactShadow), ::yr::scriptapi::TypeOf<::yr::LightContactShadow>::ops(), &::yr::typeId<::yr::LightContactShadow>, ::yr::scriptapi::TypeOf<::yr::LightContactShadow>::flags(false) },
        { "yr::SceneLightData", "struct", "", sizeof(::yr::SceneLightData), alignof(::yr::SceneLightData), ::yr::scriptapi::TypeOf<::yr::SceneLightData>::ops(), &::yr::typeId<::yr::SceneLightData>, ::yr::scriptapi::TypeOf<::yr::SceneLightData>::flags(false) },
        { "yr::ShadowSlot", "struct", "", sizeof(::yr::ShadowSlot), alignof(::yr::ShadowSlot), ::yr::scriptapi::TypeOf<::yr::ShadowSlot>::ops(), &::yr::typeId<::yr::ShadowSlot>, ::yr::scriptapi::TypeOf<::yr::ShadowSlot>::flags(false) },
        { "yr::SceneShadowData", "struct", "", sizeof(::yr::SceneShadowData), alignof(::yr::SceneShadowData), ::yr::scriptapi::TypeOf<::yr::SceneShadowData>::ops(), &::yr::typeId<::yr::SceneShadowData>, ::yr::scriptapi::TypeOf<::yr::SceneShadowData>::flags(false) },
        { "yr::SceneLightBlock", "struct", "", sizeof(::yr::SceneLightBlock), alignof(::yr::SceneLightBlock), ::yr::scriptapi::TypeOf<::yr::SceneLightBlock>::ops(), &::yr::typeId<::yr::SceneLightBlock>, ::yr::scriptapi::TypeOf<::yr::SceneLightBlock>::flags(false) },
        { "yr::OccluderShape", "enum", "", sizeof(::yr::OccluderShape), alignof(::yr::OccluderShape), ::yr::scriptapi::TypeOf<::yr::OccluderShape>::ops(), &::yr::typeId<::yr::OccluderShape>, ::yr::scriptapi::TypeOf<::yr::OccluderShape>::flags(false) },
        { "yr::SceneOccluderData", "struct", "", sizeof(::yr::SceneOccluderData), alignof(::yr::SceneOccluderData), ::yr::scriptapi::TypeOf<::yr::SceneOccluderData>::ops(), &::yr::typeId<::yr::SceneOccluderData>, ::yr::scriptapi::TypeOf<::yr::SceneOccluderData>::flags(false) },
        { "yr::ViewSortOrder", "enum", "", sizeof(::yr::ViewSortOrder), alignof(::yr::ViewSortOrder), ::yr::scriptapi::TypeOf<::yr::ViewSortOrder>::ops(), &::yr::typeId<::yr::ViewSortOrder>, ::yr::scriptapi::TypeOf<::yr::ViewSortOrder>::flags(false) },
        { "yr::ScenePass", "class", "", sizeof(::yr::ScenePass), alignof(::yr::ScenePass), ::yr::scriptapi::TypeOf<::yr::ScenePass>::ops(), &::yr::typeId<::yr::ScenePass>, ::yr::scriptapi::TypeOf<::yr::ScenePass>::flags(false) },
        { "yr::SceneGeometryKind", "enum", "", sizeof(::yr::SceneGeometryKind), alignof(::yr::SceneGeometryKind), ::yr::scriptapi::TypeOf<::yr::SceneGeometryKind>::ops(), &::yr::typeId<::yr::SceneGeometryKind>, ::yr::scriptapi::TypeOf<::yr::SceneGeometryKind>::flags(false) },
        { "yr::SceneGeometry", "struct", "", sizeof(::yr::SceneGeometry), alignof(::yr::SceneGeometry), ::yr::scriptapi::TypeOf<::yr::SceneGeometry>::ops(), &::yr::typeId<::yr::SceneGeometry>, ::yr::scriptapi::TypeOf<::yr::SceneGeometry>::flags(false) },
        { "yr::SceneInstanceRecord", "struct", "", sizeof(::yr::SceneInstanceRecord), alignof(::yr::SceneInstanceRecord), ::yr::scriptapi::TypeOf<::yr::SceneInstanceRecord>::ops(), &::yr::typeId<::yr::SceneInstanceRecord>, ::yr::scriptapi::TypeOf<::yr::SceneInstanceRecord>::flags(false) },
        { "yr::ViewSortMode", "enum", "", sizeof(::yr::ViewSortMode), alignof(::yr::ViewSortMode), ::yr::scriptapi::TypeOf<::yr::ViewSortMode>::ops(), &::yr::typeId<::yr::ViewSortMode>, ::yr::scriptapi::TypeOf<::yr::ViewSortMode>::flags(false) },
        { "yr::RenderItem3DBase", "class", "", sizeof(::yr::RenderItem3DBase), alignof(::yr::RenderItem3DBase), ::yr::scriptapi::TypeOf<::yr::RenderItem3DBase>::ops(), &::yr::typeId<::yr::RenderItem3DBase>, ::yr::scriptapi::TypeOf<::yr::RenderItem3DBase>::flags(false) },
        { "yr::SceneLightBase", "class", "", sizeof(::yr::SceneLightBase), alignof(::yr::SceneLightBase), ::yr::scriptapi::TypeOf<::yr::SceneLightBase>::ops(), &::yr::typeId<::yr::SceneLightBase>, ::yr::scriptapi::TypeOf<::yr::SceneLightBase>::flags(false) },
        { "yr::SceneOccluderBase", "class", "", sizeof(::yr::SceneOccluderBase), alignof(::yr::SceneOccluderBase), ::yr::scriptapi::TypeOf<::yr::SceneOccluderBase>::ops(), &::yr::typeId<::yr::SceneOccluderBase>, ::yr::scriptapi::TypeOf<::yr::SceneOccluderBase>::flags(false) },
        { "yr::SceneGeometryAccess", "enum", "", sizeof(::yr::SceneGeometryAccess), alignof(::yr::SceneGeometryAccess), ::yr::scriptapi::TypeOf<::yr::SceneGeometryAccess>::ops(), &::yr::typeId<::yr::SceneGeometryAccess>, ::yr::scriptapi::TypeOf<::yr::SceneGeometryAccess>::flags(false) },
        { "yr::Scene2DBase", "class", "", sizeof(::yr::Scene2DBase), alignof(::yr::Scene2DBase), ::yr::scriptapi::TypeOf<::yr::Scene2DBase>::ops(), &::yr::typeId<::yr::Scene2DBase>, ::yr::scriptapi::TypeOf<::yr::Scene2DBase>::flags(false) },
        { "yr::View2D", "class", "", sizeof(::yr::View2D), alignof(::yr::View2D), ::yr::scriptapi::TypeOf<::yr::View2D>::ops(), &::yr::typeId<::yr::View2D>, ::yr::scriptapi::TypeOf<::yr::View2D>::flags(false) },
        { "yr::SceneLight2DBase", "class", "", sizeof(::yr::SceneLight2DBase), alignof(::yr::SceneLight2DBase), ::yr::scriptapi::TypeOf<::yr::SceneLight2DBase>::ops(), &::yr::typeId<::yr::SceneLight2DBase>, ::yr::scriptapi::TypeOf<::yr::SceneLight2DBase>::flags(false) },
        { "yr::SceneBounds2D", "enum", "", sizeof(::yr::SceneBounds2D), alignof(::yr::SceneBounds2D), ::yr::scriptapi::TypeOf<::yr::SceneBounds2D>::ops(), &::yr::typeId<::yr::SceneBounds2D>, ::yr::scriptapi::TypeOf<::yr::SceneBounds2D>::flags(false) },
        { "yr::SceneInstanceData2D", "struct", "", sizeof(::yr::SceneInstanceData2D), alignof(::yr::SceneInstanceData2D), ::yr::scriptapi::TypeOf<::yr::SceneInstanceData2D>::ops(), &::yr::typeId<::yr::SceneInstanceData2D>, ::yr::scriptapi::TypeOf<::yr::SceneInstanceData2D>::flags(false) },
        { "yr::SceneViewData2D", "struct", "", sizeof(::yr::SceneViewData2D), alignof(::yr::SceneViewData2D), ::yr::scriptapi::TypeOf<::yr::SceneViewData2D>::ops(), &::yr::typeId<::yr::SceneViewData2D>, ::yr::scriptapi::TypeOf<::yr::SceneViewData2D>::flags(false) },
        { "yr::SceneLightData2D", "struct", "", sizeof(::yr::SceneLightData2D), alignof(::yr::SceneLightData2D), ::yr::scriptapi::TypeOf<::yr::SceneLightData2D>::ops(), &::yr::typeId<::yr::SceneLightData2D>, ::yr::scriptapi::TypeOf<::yr::SceneLightData2D>::flags(false) },
        { "yr::ViewSortMode2D", "enum", "", sizeof(::yr::ViewSortMode2D), alignof(::yr::ViewSortMode2D), ::yr::scriptapi::TypeOf<::yr::ViewSortMode2D>::ops(), &::yr::typeId<::yr::ViewSortMode2D>, ::yr::scriptapi::TypeOf<::yr::ViewSortMode2D>::flags(false) },
        { "yr::ScissorRect2D", "struct", "", sizeof(::yr::ScissorRect2D), alignof(::yr::ScissorRect2D), ::yr::scriptapi::TypeOf<::yr::ScissorRect2D>::ops(), &::yr::typeId<::yr::ScissorRect2D>, ::yr::scriptapi::TypeOf<::yr::ScissorRect2D>::flags(false) },
        { "yr::RenderItem2DBase", "class", "", sizeof(::yr::RenderItem2DBase), alignof(::yr::RenderItem2DBase), ::yr::scriptapi::TypeOf<::yr::RenderItem2DBase>::ops(), &::yr::typeId<::yr::RenderItem2DBase>, ::yr::scriptapi::TypeOf<::yr::RenderItem2DBase>::flags(false) },
        { "yr::ShadowAtlas", "class", "", sizeof(::yr::ShadowAtlas), alignof(::yr::ShadowAtlas), ::yr::scriptapi::TypeOf<::yr::ShadowAtlas>::ops(), &::yr::typeId<::yr::ShadowAtlas>, ::yr::scriptapi::TypeOf<::yr::ShadowAtlas>::flags(false) },
        { "yr::StageSceneContext", "class", "", sizeof(::yr::StageSceneContext), alignof(::yr::StageSceneContext), ::yr::scriptapi::TypeOf<::yr::StageSceneContext>::ops(), &::yr::typeId<::yr::StageSceneContext>, ::yr::scriptapi::TypeOf<::yr::StageSceneContext>::flags(false) },
        { "yr::BuiltinShape", "class", "", sizeof(::yr::BuiltinShape), alignof(::yr::BuiltinShape), ::yr::scriptapi::TypeOf<::yr::BuiltinShape>::ops(), &::yr::typeId<::yr::BuiltinShape>, ::yr::scriptapi::TypeOf<::yr::BuiltinShape>::flags(false) },
        { "yr::StageTransform", "struct", "", sizeof(::yr::StageTransform), alignof(::yr::StageTransform), ::yr::scriptapi::TypeOf<::yr::StageTransform>::ops(), &::yr::typeId<::yr::StageTransform>, ::yr::scriptapi::TypeOf<::yr::StageTransform>::flags(false) },
        { "yr::StageModelHold", "struct", "", sizeof(::yr::StageModelHold), alignof(::yr::StageModelHold), ::yr::scriptapi::TypeOf<::yr::StageModelHold>::ops(), &::yr::typeId<::yr::StageModelHold>, ::yr::scriptapi::TypeOf<::yr::StageModelHold>::flags(false) },
        { "yr::StageRenderItem", "struct", "", sizeof(::yr::StageRenderItem), alignof(::yr::StageRenderItem), ::yr::scriptapi::TypeOf<::yr::StageRenderItem>::ops(), &::yr::typeId<::yr::StageRenderItem>, ::yr::scriptapi::TypeOf<::yr::StageRenderItem>::flags(false) },
        { "yr::StageLight", "struct", "", sizeof(::yr::StageLight), alignof(::yr::StageLight), ::yr::scriptapi::TypeOf<::yr::StageLight>::ops(), &::yr::typeId<::yr::StageLight>, ::yr::scriptapi::TypeOf<::yr::StageLight>::flags(false) },
        { "yr::StageOccluder", "struct", "", sizeof(::yr::StageOccluder), alignof(::yr::StageOccluder), ::yr::scriptapi::TypeOf<::yr::StageOccluder>::ops(), &::yr::typeId<::yr::StageOccluder>, ::yr::scriptapi::TypeOf<::yr::StageOccluder>::flags(false) },
        { "yr::StageCamera", "struct", "", sizeof(::yr::StageCamera), alignof(::yr::StageCamera), ::yr::scriptapi::TypeOf<::yr::StageCamera>::ops(), &::yr::typeId<::yr::StageCamera>, ::yr::scriptapi::TypeOf<::yr::StageCamera>::flags(false) },
        { "yr::ModelSpawnOptions", "struct", "", sizeof(::yr::ModelSpawnOptions), alignof(::yr::ModelSpawnOptions), ::yr::scriptapi::TypeOf<::yr::ModelSpawnOptions>::ops(), &::yr::typeId<::yr::ModelSpawnOptions>, ::yr::scriptapi::TypeOf<::yr::ModelSpawnOptions>::flags(false) },
        { "yr::StageScene2DContext", "class", "", sizeof(::yr::StageScene2DContext), alignof(::yr::StageScene2DContext), ::yr::scriptapi::TypeOf<::yr::StageScene2DContext>::ops(), &::yr::typeId<::yr::StageScene2DContext>, ::yr::scriptapi::TypeOf<::yr::StageScene2DContext>::flags(false) },
        { "yr::Material2DRef", "class", "", sizeof(::yr::Material2DRef), alignof(::yr::Material2DRef), ::yr::scriptapi::TypeOf<::yr::Material2DRef>::ops(), &::yr::typeId<::yr::Material2DRef>, ::yr::scriptapi::TypeOf<::yr::Material2DRef>::flags(false) },
        { "yr::Material2DTarget", "struct", "", sizeof(::yr::Material2DTarget), alignof(::yr::Material2DTarget), ::yr::scriptapi::TypeOf<::yr::Material2DTarget>::ops(), &::yr::typeId<::yr::Material2DTarget>, ::yr::scriptapi::TypeOf<::yr::Material2DTarget>::flags(false) },
        { "yr::StageMaterial2D", "struct", "", sizeof(::yr::StageMaterial2D), alignof(::yr::StageMaterial2D), ::yr::scriptapi::TypeOf<::yr::StageMaterial2D>::ops(), &::yr::typeId<::yr::StageMaterial2D>, ::yr::scriptapi::TypeOf<::yr::StageMaterial2D>::flags(false) },
        { "yr::StageTransform2D", "struct", "", sizeof(::yr::StageTransform2D), alignof(::yr::StageTransform2D), ::yr::scriptapi::TypeOf<::yr::StageTransform2D>::ops(), &::yr::typeId<::yr::StageTransform2D>, ::yr::scriptapi::TypeOf<::yr::StageTransform2D>::flags(false) },
        { "yr::StageDraw2D", "struct", "", sizeof(::yr::StageDraw2D), alignof(::yr::StageDraw2D), ::yr::scriptapi::TypeOf<::yr::StageDraw2D>::ops(), &::yr::typeId<::yr::StageDraw2D>, ::yr::scriptapi::TypeOf<::yr::StageDraw2D>::flags(false) },
        { "yr::StageMask2D", "struct", "", sizeof(::yr::StageMask2D), alignof(::yr::StageMask2D), ::yr::scriptapi::TypeOf<::yr::StageMask2D>::ops(), &::yr::typeId<::yr::StageMask2D>, ::yr::scriptapi::TypeOf<::yr::StageMask2D>::flags(false) },
        { "yr::StageLight2D", "struct", "", sizeof(::yr::StageLight2D), alignof(::yr::StageLight2D), ::yr::scriptapi::TypeOf<::yr::StageLight2D>::ops(), &::yr::typeId<::yr::StageLight2D>, ::yr::scriptapi::TypeOf<::yr::StageLight2D>::flags(false) },
        { "yr::StageLighting2D", "struct", "", sizeof(::yr::StageLighting2D), alignof(::yr::StageLighting2D), ::yr::scriptapi::TypeOf<::yr::StageLighting2D>::ops(), &::yr::typeId<::yr::StageLighting2D>, ::yr::scriptapi::TypeOf<::yr::StageLighting2D>::flags(false) },
        { "yr::StageGradient2D", "struct", "", sizeof(::yr::StageGradient2D), alignof(::yr::StageGradient2D), ::yr::scriptapi::TypeOf<::yr::StageGradient2D>::ops(), &::yr::typeId<::yr::StageGradient2D>, ::yr::scriptapi::TypeOf<::yr::StageGradient2D>::flags(false) },
        { "yr::StageSprite2D", "struct", "", sizeof(::yr::StageSprite2D), alignof(::yr::StageSprite2D), ::yr::scriptapi::TypeOf<::yr::StageSprite2D>::ops(), &::yr::typeId<::yr::StageSprite2D>, ::yr::scriptapi::TypeOf<::yr::StageSprite2D>::flags(false) },
        { "yr::StageSpriteAnim2D", "struct", "", sizeof(::yr::StageSpriteAnim2D), alignof(::yr::StageSpriteAnim2D), ::yr::scriptapi::TypeOf<::yr::StageSpriteAnim2D>::ops(), &::yr::typeId<::yr::StageSpriteAnim2D>, ::yr::scriptapi::TypeOf<::yr::StageSpriteAnim2D>::flags(false) },
        { "yr::StageNineSlice2D", "struct", "", sizeof(::yr::StageNineSlice2D), alignof(::yr::StageNineSlice2D), ::yr::scriptapi::TypeOf<::yr::StageNineSlice2D>::ops(), &::yr::typeId<::yr::StageNineSlice2D>, ::yr::scriptapi::TypeOf<::yr::StageNineSlice2D>::flags(false) },
        { "yr::StageShape2D", "struct", "", sizeof(::yr::StageShape2D), alignof(::yr::StageShape2D), ::yr::scriptapi::TypeOf<::yr::StageShape2D>::ops(), &::yr::typeId<::yr::StageShape2D>, ::yr::scriptapi::TypeOf<::yr::StageShape2D>::flags(false) },
        { "yr::StagePolyline2D", "struct", "", sizeof(::yr::StagePolyline2D), alignof(::yr::StagePolyline2D), ::yr::scriptapi::TypeOf<::yr::StagePolyline2D>::ops(), &::yr::typeId<::yr::StagePolyline2D>, ::yr::scriptapi::TypeOf<::yr::StagePolyline2D>::flags(false) },
        { "yr::StagePolygon2D", "struct", "", sizeof(::yr::StagePolygon2D), alignof(::yr::StagePolygon2D), ::yr::scriptapi::TypeOf<::yr::StagePolygon2D>::ops(), &::yr::typeId<::yr::StagePolygon2D>, ::yr::scriptapi::TypeOf<::yr::StagePolygon2D>::flags(false) },
        { "yr::StageText2D", "struct", "", sizeof(::yr::StageText2D), alignof(::yr::StageText2D), ::yr::scriptapi::TypeOf<::yr::StageText2D>::ops(), &::yr::typeId<::yr::StageText2D>, ::yr::scriptapi::TypeOf<::yr::StageText2D>::flags(false) },
        { "yr::StageTileMap2D", "struct", "", sizeof(::yr::StageTileMap2D), alignof(::yr::StageTileMap2D), ::yr::scriptapi::TypeOf<::yr::StageTileMap2D>::ops(), &::yr::typeId<::yr::StageTileMap2D>, ::yr::scriptapi::TypeOf<::yr::StageTileMap2D>::flags(false) },
        { "yr::StageCamera2D", "struct", "", sizeof(::yr::StageCamera2D), alignof(::yr::StageCamera2D), ::yr::scriptapi::TypeOf<::yr::StageCamera2D>::ops(), &::yr::typeId<::yr::StageCamera2D>, ::yr::scriptapi::TypeOf<::yr::StageCamera2D>::flags(false) },
        { "yr::TransformTap<3>", "class", "", sizeof(::yr::TransformTap<3>), alignof(::yr::TransformTap<3>), ::yr::scriptapi::TypeOf<::yr::TransformTap<3>>::ops(), &::yr::typeId<::yr::TransformTap<3>>, ::yr::scriptapi::TypeOf<::yr::TransformTap<3>>::flags(false) },
        { "yr::TransformTap<2>", "class", "", sizeof(::yr::TransformTap<2>), alignof(::yr::TransformTap<2>), ::yr::scriptapi::TypeOf<::yr::TransformTap<2>>::ops(), &::yr::typeId<::yr::TransformTap<2>>, ::yr::scriptapi::TypeOf<::yr::TransformTap<2>>::flags(false) },
        { "yr::Transform3D<>", "class", "", sizeof(::yr::Transform3D<>), alignof(::yr::Transform3D<>), ::yr::scriptapi::TypeOf<::yr::Transform3D<>>::ops(), &::yr::typeId<::yr::Transform3D<>>, ::yr::scriptapi::TypeOf<::yr::Transform3D<>>::flags(false) },
        { "yr::AssetRef<MeshAsset>", "class", "", sizeof(::yr::AssetRef<MeshAsset>), alignof(::yr::AssetRef<MeshAsset>), ::yr::scriptapi::TypeOf<::yr::AssetRef<MeshAsset>>::ops(), &::yr::typeId<::yr::AssetRef<MeshAsset>>, ::yr::scriptapi::TypeOf<::yr::AssetRef<MeshAsset>>::flags(false) },
        { "yr::RenderItem3D<>", "class", "", sizeof(::yr::RenderItem3D<>), alignof(::yr::RenderItem3D<>), ::yr::scriptapi::TypeOf<::yr::RenderItem3D<>>::ops(), &::yr::typeId<::yr::RenderItem3D<>>, ::yr::scriptapi::TypeOf<::yr::RenderItem3D<>>::flags(false) },
        { "yr::SceneLight<>", "class", "", sizeof(::yr::SceneLight<>), alignof(::yr::SceneLight<>), ::yr::scriptapi::TypeOf<::yr::SceneLight<>>::ops(), &::yr::typeId<::yr::SceneLight<>>, ::yr::scriptapi::TypeOf<::yr::SceneLight<>>::flags(false) },
        { "yr::SceneOccluder<>", "class", "", sizeof(::yr::SceneOccluder<>), alignof(::yr::SceneOccluder<>), ::yr::scriptapi::TypeOf<::yr::SceneOccluder<>>::ops(), &::yr::typeId<::yr::SceneOccluder<>>, ::yr::scriptapi::TypeOf<::yr::SceneOccluder<>>::flags(false) },
        { "yr::AssetRef<Material2DAsset>", "class", "", sizeof(::yr::AssetRef<Material2DAsset>), alignof(::yr::AssetRef<Material2DAsset>), ::yr::scriptapi::TypeOf<::yr::AssetRef<Material2DAsset>>::ops(), &::yr::typeId<::yr::AssetRef<Material2DAsset>>, ::yr::scriptapi::TypeOf<::yr::AssetRef<Material2DAsset>>::flags(false) },
        { "yr::Transform2D<>", "class", "", sizeof(::yr::Transform2D<>), alignof(::yr::Transform2D<>), ::yr::scriptapi::TypeOf<::yr::Transform2D<>>::ops(), &::yr::typeId<::yr::Transform2D<>>, ::yr::scriptapi::TypeOf<::yr::Transform2D<>>::flags(false) },
        { "yr::AssetRef<Texture>", "class", "", sizeof(::yr::AssetRef<Texture>), alignof(::yr::AssetRef<Texture>), ::yr::scriptapi::TypeOf<::yr::AssetRef<Texture>>::ops(), &::yr::typeId<::yr::AssetRef<Texture>>, ::yr::scriptapi::TypeOf<::yr::AssetRef<Texture>>::flags(false) },
        { "yr::SceneLight2D<>", "class", "", sizeof(::yr::SceneLight2D<>), alignof(::yr::SceneLight2D<>), ::yr::scriptapi::TypeOf<::yr::SceneLight2D<>>::ops(), &::yr::typeId<::yr::SceneLight2D<>>, ::yr::scriptapi::TypeOf<::yr::SceneLight2D<>>::flags(false) },
        { "yr::AssetRef<SpriteSheet>", "class", "", sizeof(::yr::AssetRef<SpriteSheet>), alignof(::yr::AssetRef<SpriteSheet>), ::yr::scriptapi::TypeOf<::yr::AssetRef<SpriteSheet>>::ops(), &::yr::typeId<::yr::AssetRef<SpriteSheet>>, ::yr::scriptapi::TypeOf<::yr::AssetRef<SpriteSheet>>::flags(false) },
        { "yr::AssetRef<SpriteAnimation>", "class", "", sizeof(::yr::AssetRef<SpriteAnimation>), alignof(::yr::AssetRef<SpriteAnimation>), ::yr::scriptapi::TypeOf<::yr::AssetRef<SpriteAnimation>>::ops(), &::yr::typeId<::yr::AssetRef<SpriteAnimation>>, ::yr::scriptapi::TypeOf<::yr::AssetRef<SpriteAnimation>>::flags(false) },
        { "yr::AssetRef<Font>", "class", "", sizeof(::yr::AssetRef<Font>), alignof(::yr::AssetRef<Font>), ::yr::scriptapi::TypeOf<::yr::AssetRef<Font>>::ops(), &::yr::typeId<::yr::AssetRef<Font>>, ::yr::scriptapi::TypeOf<::yr::AssetRef<Font>>::flags(false) },
        { "yr::AssetRef<TileMap>", "class", "", sizeof(::yr::AssetRef<TileMap>), alignof(::yr::AssetRef<TileMap>), ::yr::scriptapi::TypeOf<::yr::AssetRef<TileMap>>::ops(), &::yr::typeId<::yr::AssetRef<TileMap>>, ::yr::scriptapi::TypeOf<::yr::AssetRef<TileMap>>::flags(false) },
    };
    const ::yr::ScriptApiField FIELDS[] = {
        { "yr::SceneInstanceData", "model", "cmat4", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::SceneInstanceData*>(o)->model)); } },
        { "yr::SceneInstanceData", "normal", "cmat3", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::SceneInstanceData*>(o)->normal)); } },
        { "yr::SceneInstanceData", "user", "vec4", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::SceneInstanceData*>(o)->user)); } },
        { "yr::SceneViewData", "view", "cmat4", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::SceneViewData*>(o)->view)); } },
        { "yr::SceneViewData", "proj", "cmat4", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::SceneViewData*>(o)->proj)); } },
        { "yr::SceneViewData", "viewProj", "cmat4", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::SceneViewData*>(o)->viewProj)); } },
        { "yr::SceneViewData", "cameraPosition", "vec4", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::SceneViewData*>(o)->cameraPosition)); } },
        { "yr::SceneViewData", "targetSize", "vec4", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::SceneViewData*>(o)->targetSize)); } },
        { "yr::SceneViewData", "toneMap", "vec4", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::SceneViewData*>(o)->toneMap)); } },
        { "yr::SceneViewData", "invViewProj", "cmat4", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::SceneViewData*>(o)->invViewProj)); } },
        { "yr::SceneViewData", "prevViewProj", "cmat4", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::SceneViewData*>(o)->prevViewProj)); } },
        { "yr::SceneViewData", "pixelToNdc", "vec4", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::SceneViewData*>(o)->pixelToNdc)); } },
        { "yr::SceneViewData", "jitter", "vec4", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::SceneViewData*>(o)->jitter)); } },
        { "yr::SceneLightData", "positionRange", "vec4", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::SceneLightData*>(o)->positionRange)); } },
        { "yr::SceneLightData", "directionType", "vec4", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::SceneLightData*>(o)->directionType)); } },
        { "yr::SceneLightData", "colorIntensity", "vec4", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::SceneLightData*>(o)->colorIntensity)); } },
        { "yr::SceneLightData", "spot", "vec4", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::SceneLightData*>(o)->spot)); } },
        { "yr::ShadowSlot", "viewProj", "cmat4", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::ShadowSlot*>(o)->viewProj)); } },
        { "yr::ShadowSlot", "rect", "vec4", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::ShadowSlot*>(o)->rect)); } },
        { "yr::ShadowSlot", "splitFar", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::ShadowSlot*>(o)->splitFar)); } },
        { "yr::SceneShadowData", "viewProj", "cmat4", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::SceneShadowData*>(o)->viewProj)); } },
        { "yr::SceneShadowData", "rect", "vec4", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::SceneShadowData*>(o)->rect)); } },
        { "yr::SceneShadowData", "params", "vec4", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::SceneShadowData*>(o)->params)); } },
        { "yr::SceneLightBlock", "ambientSky", "vec4", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::SceneLightBlock*>(o)->ambientSky)); } },
        { "yr::SceneLightBlock", "ambientGround", "vec4", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::SceneLightBlock*>(o)->ambientGround)); } },
        { "yr::SceneOccluderData", "center", "vec4", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::SceneOccluderData*>(o)->center)); } },
        { "yr::SceneOccluderData", "axisX", "vec4", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::SceneOccluderData*>(o)->axisX)); } },
        { "yr::SceneOccluderData", "axisY", "vec4", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::SceneOccluderData*>(o)->axisY)); } },
        { "yr::SceneOccluderData", "axisZ", "vec4", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::SceneOccluderData*>(o)->axisZ)); } },
        { "yr::SceneOccluderData", "shape", "OccluderShape", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::SceneOccluderData*>(o)->shape)); } },
        { "yr::SceneGeometry", "mesh", "Mesh", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::SceneGeometry*>(o)->mesh)); } },
        { "yr::SceneGeometry", "instances", "Mesh", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::SceneGeometry*>(o)->instances)); } },
        { "yr::SceneGeometry", "first", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::SceneGeometry*>(o)->first)); } },
        { "yr::SceneGeometry", "count", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::SceneGeometry*>(o)->count)); } },
        { "yr::SceneGeometry", "firstInstance", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::SceneGeometry*>(o)->firstInstance)); } },
        { "yr::SceneGeometry", "instanceCount", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::SceneGeometry*>(o)->instanceCount)); } },
        { "yr::SceneGeometry", "kind", "SceneGeometryKind", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::SceneGeometry*>(o)->kind)); } },
        { "yr::SceneInstanceRecord", "albedo", "vec4", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::SceneInstanceRecord*>(o)->albedo)); } },
        { "yr::SceneInstanceRecord", "emissive", "vec4", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::SceneInstanceRecord*>(o)->emissive)); } },
        { "yr::RenderItem3D<>", "source", "yr::TransformTap<3>", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::RenderItem3D<>*>(o)->source)); } },
        { "yr::SceneLight<>", "source", "yr::TransformTap<3>", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::SceneLight<>*>(o)->source)); } },
        { "yr::SceneOccluder<>", "source", "yr::TransformTap<3>", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::SceneOccluder<>*>(o)->source)); } },
        { "yr::View3D", "camera", "TransformTap<3>", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::View3D*>(o)->camera)); } },
        { "yr::SceneLight2D<>", "source", "yr::TransformTap<2>", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::SceneLight2D<>*>(o)->source)); } },
        { "yr::SceneInstanceData2D", "model", "cmat3", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::SceneInstanceData2D*>(o)->model)); } },
        { "yr::SceneInstanceData2D", "user", "vec4", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::SceneInstanceData2D*>(o)->user)); } },
        { "yr::SceneViewData2D", "view", "cmat3", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::SceneViewData2D*>(o)->view)); } },
        { "yr::SceneViewData2D", "proj", "cmat3", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::SceneViewData2D*>(o)->proj)); } },
        { "yr::SceneViewData2D", "viewProj", "cmat3", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::SceneViewData2D*>(o)->viewProj)); } },
        { "yr::SceneViewData2D", "cameraPosition", "vec4", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::SceneViewData2D*>(o)->cameraPosition)); } },
        { "yr::SceneViewData2D", "targetSize", "vec4", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::SceneViewData2D*>(o)->targetSize)); } },
        { "yr::SceneLightData2D", "positionRange", "vec4", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::SceneLightData2D*>(o)->positionRange)); } },
        { "yr::SceneLightData2D", "directionType", "vec4", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::SceneLightData2D*>(o)->directionType)); } },
        { "yr::SceneLightData2D", "colorIntensity", "vec4", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::SceneLightData2D*>(o)->colorIntensity)); } },
        { "yr::SceneLightData2D", "spot", "vec4", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::SceneLightData2D*>(o)->spot)); } },
        { "yr::ScissorRect2D", "x", "int32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::ScissorRect2D*>(o)->x)); } },
        { "yr::ScissorRect2D", "y", "int32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::ScissorRect2D*>(o)->y)); } },
        { "yr::ScissorRect2D", "width", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::ScissorRect2D*>(o)->width)); } },
        { "yr::ScissorRect2D", "height", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::ScissorRect2D*>(o)->height)); } },
        { "yr::View2D", "camera", "TransformTap<2>", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::View2D*>(o)->camera)); } },
        { "yr::BuiltinShape", "slices", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::BuiltinShape*>(o)->slices)); } },
        { "yr::BuiltinShape", "stacks", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::BuiltinShape*>(o)->stacks)); } },
        { "yr::StageTransform", "transform", "Transform3D<> *", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageTransform*>(o)->transform)); } },
        { "yr::StageRenderItem", "mesh", "AssetRef<MeshAsset>", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageRenderItem*>(o)->mesh)); } },
        { "yr::StageRenderItem", "item", "RenderItem3D<> *", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageRenderItem*>(o)->item)); } },
        { "yr::StageRenderItem", "modelMotion", "SceneMotion", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageRenderItem*>(o)->modelMotion)); } },
        { "yr::StageLight", "light", "SceneLight<> *", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageLight*>(o)->light)); } },
        { "yr::StageOccluder", "occluder", "SceneOccluder<> *", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageOccluder*>(o)->occluder)); } },
        { "yr::StageCamera", "fovY", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageCamera*>(o)->fovY)); } },
        { "yr::StageCamera", "zNear", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageCamera*>(o)->zNear)); } },
        { "yr::StageCamera", "zFar", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageCamera*>(o)->zFar)); } },
        { "yr::StageCamera", "height", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageCamera*>(o)->height)); } },
        { "yr::StageCamera", "transform", "Transform3D<> *", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageCamera*>(o)->transform)); } },
        { "yr::ModelSpawnOptions", "parent", "Transform3D<> *", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::ModelSpawnOptions*>(o)->parent)); } },
        { "yr::ModelSpawnOptions", "motion", "SceneMotion", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::ModelSpawnOptions*>(o)->motion)); } },
        { "yr::Material2DTarget", "texture", "const Texture *", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::Material2DTarget*>(o)->texture)); } },
        { "yr::Material2DTarget", "page", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::Material2DTarget*>(o)->page)); } },
        { "yr::StageMaterial2D", "ref", "AssetRef<Material2DAsset>", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageMaterial2D*>(o)->ref)); } },
        { "yr::StageMaterial2D", "instance", "Material2DRef", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageMaterial2D*>(o)->instance)); } },
        { "yr::StageTransform2D", "transform", "Transform2D<> *", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageTransform2D*>(o)->transform)); } },
        { "yr::StageTransform2D", "angle", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageTransform2D*>(o)->angle)); } },
        { "yr::StageDraw2D", "color", "vec4", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageDraw2D*>(o)->color)); } },
        { "yr::StageDraw2D", "sortPriority", "int32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageDraw2D*>(o)->sortPriority)); } },
        { "yr::StageDraw2D", "sortBias", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageDraw2D*>(o)->sortBias)); } },
        { "yr::StageDraw2D", "motion", "SceneMotion", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageDraw2D*>(o)->motion)); } },
        { "yr::StageDraw2D", "scissor", "vec4", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageDraw2D*>(o)->scissor)); } },
        { "yr::StageDraw2D", "mask", "Entity", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageDraw2D*>(o)->mask)); } },
        { "yr::StageDraw2D", "texture", "const Texture *", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageDraw2D*>(o)->texture)); } },
        { "yr::StageMask2D", "texture", "AssetRef<Texture>", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageMask2D*>(o)->texture)); } },
        { "yr::StageMask2D", "size", "vec2", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageMask2D*>(o)->size)); } },
        { "yr::StageMask2D", "pivot", "vec2", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageMask2D*>(o)->pivot)); } },
        { "yr::StageMask2D", "invert", "bool", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageMask2D*>(o)->invert)); } },
        { "yr::StageMask2D", "filter", "Filter", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageMask2D*>(o)->filter)); } },
        { "yr::StageMask2D", "self", "Transform2D<> *", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageMask2D*>(o)->self)); } },
        { "yr::StageLight2D", "type", "LightType", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageLight2D*>(o)->type)); } },
        { "yr::StageLight2D", "color", "vec3", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageLight2D*>(o)->color)); } },
        { "yr::StageLight2D", "intensity", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageLight2D*>(o)->intensity)); } },
        { "yr::StageLight2D", "range", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageLight2D*>(o)->range)); } },
        { "yr::StageLight2D", "height", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageLight2D*>(o)->height)); } },
        { "yr::StageLight2D", "innerAngle", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageLight2D*>(o)->innerAngle)); } },
        { "yr::StageLight2D", "outerAngle", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageLight2D*>(o)->outerAngle)); } },
        { "yr::StageLight2D", "elevation", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageLight2D*>(o)->elevation)); } },
        { "yr::StageLight2D", "castShadow", "bool", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageLight2D*>(o)->castShadow)); } },
        { "yr::StageLight2D", "sourceRadius", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageLight2D*>(o)->sourceRadius)); } },
        { "yr::StageLight2D", "light", "SceneLight2D<> *", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageLight2D*>(o)->light)); } },
        { "yr::StageLighting2D", "ambient", "vec3", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageLighting2D*>(o)->ambient)); } },
        { "yr::StageLighting2D", "heightMargin", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageLighting2D*>(o)->heightMargin)); } },
        { "yr::StageGradient2D", "from", "vec2", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageGradient2D*>(o)->from)); } },
        { "yr::StageGradient2D", "to", "vec2", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageGradient2D*>(o)->to)); } },
        { "yr::StageSprite2D", "material", "StageMaterial2D", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageSprite2D*>(o)->material)); } },
        { "yr::StageSprite2D", "draw", "StageDraw2D", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageSprite2D*>(o)->draw)); } },
        { "yr::StageSprite2D", "sheet", "AssetRef<SpriteSheet>", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageSprite2D*>(o)->sheet)); } },
        { "yr::StageSprite2D", "sprite", "String", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageSprite2D*>(o)->sprite)); } },
        { "yr::StageSprite2D", "texture", "AssetRef<Texture>", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageSprite2D*>(o)->texture)); } },
        { "yr::StageSprite2D", "uv", "vec4", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageSprite2D*>(o)->uv)); } },
        { "yr::StageSprite2D", "size", "vec2", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageSprite2D*>(o)->size)); } },
        { "yr::StageSprite2D", "pivot", "vec2", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageSprite2D*>(o)->pivot)); } },
        { "yr::StageSprite2D", "angle", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageSprite2D*>(o)->angle)); } },
        { "yr::StageSprite2D", "flipX", "bool", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageSprite2D*>(o)->flipX)); } },
        { "yr::StageSprite2D", "flipY", "bool", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageSprite2D*>(o)->flipY)); } },
        { "yr::StageSpriteAnim2D", "material", "StageMaterial2D", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageSpriteAnim2D*>(o)->material)); } },
        { "yr::StageSpriteAnim2D", "draw", "StageDraw2D", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageSpriteAnim2D*>(o)->draw)); } },
        { "yr::StageSpriteAnim2D", "animation", "AssetRef<SpriteAnimation>", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageSpriteAnim2D*>(o)->animation)); } },
        { "yr::StageSpriteAnim2D", "clip", "String", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageSpriteAnim2D*>(o)->clip)); } },
        { "yr::StageSpriteAnim2D", "autoplay", "bool", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageSpriteAnim2D*>(o)->autoplay)); } },
        { "yr::StageSpriteAnim2D", "speed", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageSpriteAnim2D*>(o)->speed)); } },
        { "yr::StageSpriteAnim2D", "live", "bool", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageSpriteAnim2D*>(o)->live)); } },
        { "yr::StageNineSlice2D", "material", "StageMaterial2D", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageNineSlice2D*>(o)->material)); } },
        { "yr::StageNineSlice2D", "draw", "StageDraw2D", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageNineSlice2D*>(o)->draw)); } },
        { "yr::StageNineSlice2D", "sheet", "AssetRef<SpriteSheet>", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageNineSlice2D*>(o)->sheet)); } },
        { "yr::StageNineSlice2D", "sprite", "String", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageNineSlice2D*>(o)->sprite)); } },
        { "yr::StageNineSlice2D", "texture", "AssetRef<Texture>", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageNineSlice2D*>(o)->texture)); } },
        { "yr::StageNineSlice2D", "uv", "vec4", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageNineSlice2D*>(o)->uv)); } },
        { "yr::StageNineSlice2D", "innerUv", "vec4", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageNineSlice2D*>(o)->innerUv)); } },
        { "yr::StageNineSlice2D", "border", "vec4", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageNineSlice2D*>(o)->border)); } },
        { "yr::StageNineSlice2D", "size", "vec2", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageNineSlice2D*>(o)->size)); } },
        { "yr::StageNineSlice2D", "pivot", "vec2", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageNineSlice2D*>(o)->pivot)); } },
        { "yr::StageNineSlice2D", "borderScale", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageNineSlice2D*>(o)->borderScale)); } },
        { "yr::StageNineSlice2D", "angle", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageNineSlice2D*>(o)->angle)); } },
        { "yr::StageShape2D", "material", "StageMaterial2D", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageShape2D*>(o)->material)); } },
        { "yr::StageShape2D", "draw", "StageDraw2D", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageShape2D*>(o)->draw)); } },
        { "yr::StageShape2D", "gradient", "StageGradient2D", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageShape2D*>(o)->gradient)); } },
        { "yr::StageShape2D", "size", "vec2", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageShape2D*>(o)->size)); } },
        { "yr::StageShape2D", "pivot", "vec2", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageShape2D*>(o)->pivot)); } },
        { "yr::StageShape2D", "center", "vec2", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageShape2D*>(o)->center)); } },
        { "yr::StageShape2D", "angle", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageShape2D*>(o)->angle)); } },
        { "yr::StageShape2D", "cornerRadius", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageShape2D*>(o)->cornerRadius)); } },
        { "yr::StageShape2D", "strokeWidth", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageShape2D*>(o)->strokeWidth)); } },
        { "yr::StageShape2D", "strokeColor", "vec4", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageShape2D*>(o)->strokeColor)); } },
        { "yr::StagePolyline2D", "material", "StageMaterial2D", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StagePolyline2D*>(o)->material)); } },
        { "yr::StagePolyline2D", "draw", "StageDraw2D", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StagePolyline2D*>(o)->draw)); } },
        { "yr::StagePolyline2D", "gradient", "StageGradient2D", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StagePolyline2D*>(o)->gradient)); } },
        { "yr::StagePolyline2D", "width", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StagePolyline2D*>(o)->width)); } },
        { "yr::StagePolyline2D", "pixelWidth", "bool", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StagePolyline2D*>(o)->pixelWidth)); } },
        { "yr::StagePolyline2D", "miterLimit", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StagePolyline2D*>(o)->miterLimit)); } },
        { "yr::StagePolyline2D", "closed", "bool", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StagePolyline2D*>(o)->closed)); } },
        { "yr::StagePolygon2D", "material", "StageMaterial2D", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StagePolygon2D*>(o)->material)); } },
        { "yr::StagePolygon2D", "draw", "StageDraw2D", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StagePolygon2D*>(o)->draw)); } },
        { "yr::StagePolygon2D", "gradient", "StageGradient2D", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StagePolygon2D*>(o)->gradient)); } },
        { "yr::StageText2D", "material", "StageMaterial2D", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageText2D*>(o)->material)); } },
        { "yr::StageText2D", "draw", "StageDraw2D", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageText2D*>(o)->draw)); } },
        { "yr::StageText2D", "font", "AssetRef<Font>", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageText2D*>(o)->font)); } },
        { "yr::StageText2D", "text", "String", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageText2D*>(o)->text)); } },
        { "yr::StageText2D", "size", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageText2D*>(o)->size)); } },
        { "yr::StageText2D", "box", "vec2", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageText2D*>(o)->box)); } },
        { "yr::StageText2D", "lineSpacing", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageText2D*>(o)->lineSpacing)); } },
        { "yr::StageText2D", "letterSpacing", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageText2D*>(o)->letterSpacing)); } },
        { "yr::StageText2D", "wrap", "bool", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageText2D*>(o)->wrap)); } },
        { "yr::StageTileMap2D", "material", "StageMaterial2D", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageTileMap2D*>(o)->material)); } },
        { "yr::StageTileMap2D", "draw", "StageDraw2D", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageTileMap2D*>(o)->draw)); } },
        { "yr::StageTileMap2D", "map", "AssetRef<TileMap>", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageTileMap2D*>(o)->map)); } },
        { "yr::StageTileMap2D", "animate", "bool", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageTileMap2D*>(o)->animate)); } },
        { "yr::StageTileMap2D", "live", "bool", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageTileMap2D*>(o)->live)); } },
        { "yr::StageCamera2D", "viewSize", "vec2", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageCamera2D*>(o)->viewSize)); } },
        { "yr::StageCamera2D", "zoom", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageCamera2D*>(o)->zoom)); } },
        { "yr::StageCamera2D", "follow", "Entity", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageCamera2D*>(o)->follow)); } },
        { "yr::StageCamera2D", "offset", "vec2", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageCamera2D*>(o)->offset)); } },
        { "yr::StageCamera2D", "deadZone", "vec2", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageCamera2D*>(o)->deadZone)); } },
        { "yr::StageCamera2D", "halfLife", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageCamera2D*>(o)->halfLife)); } },
        { "yr::StageCamera2D", "bounds", "vec4", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageCamera2D*>(o)->bounds)); } },
        { "yr::StageCamera2D", "pixelSnap", "bool", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageCamera2D*>(o)->pixelSnap)); } },
        { "yr::StageCamera2D", "followed", "Entity", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageCamera2D*>(o)->followed)); } },
        { "yr::StageCamera2D", "self", "Transform2D<> *", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StageCamera2D*>(o)->self)); } },
    };
    const ::yr::ScriptApiFunction FUNCTIONS[] = {
        { "", "yr::coversAffine", "bool (Affine, Affine)", ::yr::YRSA_0, uint8_t(0 | 0) },
        { "", "yr::isValidAffine", "bool (Affine)", ::yr::YRSA_1, uint8_t(0 | 0) },
        { "", "yr::isShearingAffine", "bool (Affine)", ::yr::YRSA_2, uint8_t(0 | 0) },
        { "", "yr::isFeasibleParent", "bool (Affine, Affine)", ::yr::YRSA_3, uint8_t(0 | 0) },
        { "yr::Transform3D<>", "makeGlobalRoot", "bool ()", ::yr::YRSA_4, uint8_t(0 | 0) },
        { "yr::Transform3D<>", "getLocalPosition", "Vec () const", ::yr::YRSA_5, uint8_t(0 | 0) },
        { "yr::Transform3D<>", "getLocalRotation", "Rot () const", ::yr::YRSA_6, uint8_t(0 | 0) },
        { "yr::Transform3D<>", "getLocalScale", "Vec () const", ::yr::YRSA_7, uint8_t(0 | 0) },
        { "yr::Transform3D<>", "getLocalShear", "Shear () const", ::yr::YRSA_8, uint8_t(0 | 0) },
        { "yr::Transform3D<>", "getGlobalPosition", "Vec () const", ::yr::YRSA_9, uint8_t(0 | 0) },
        { "yr::Transform3D<>", "getGlobalTransform", "Mat () const", ::yr::YRSA_10, uint8_t(0 | 0) },
        { "yr::Transform3D<>", "setLocalPosition", "void (const Vec &)", ::yr::YRSA_11, uint8_t(0 | 0) },
        { "yr::Transform3D<>", "addLocalPosition", "void (const Vec &)", ::yr::YRSA_12, uint8_t(0 | 0) },
        { "yr::Transform3D<>", "setLocalRotation", "void (const Rot &)", ::yr::YRSA_13, uint8_t(0 | 0) },
        { "yr::Transform3D<>", "addLocalRotation", "void (const Rot &)", ::yr::YRSA_14, uint8_t(0 | 0) },
        { "yr::Transform3D<>", "setLocalScale", "void (const Vec &)", ::yr::YRSA_15, uint8_t(0 | 0) },
        { "yr::Transform3D<>", "setLocalUniformScale", "void (float)", ::yr::YRSA_16, uint8_t(0 | 0) },
        { "yr::Transform3D<>", "setLocalShear", "void (const Shear &)", ::yr::YRSA_17, uint8_t(0 | 0) },
        { "yr::Transform3D<>", "setGlobalPosition", "bool (const Vec &)", ::yr::YRSA_18, uint8_t(0 | 0) },
        { "yr::Transform3D<>", "addGlobalPosition", "bool (const Vec &)", ::yr::YRSA_19, uint8_t(0 | 0) },
        { "yr::Transform2D<>", "makeGlobalRoot", "bool ()", ::yr::YRSA_20, uint8_t(0 | 0) },
        { "yr::Transform2D<>", "getLocalPosition", "Vec () const", ::yr::YRSA_21, uint8_t(0 | 0) },
        { "yr::Transform2D<>", "getLocalRotation", "Rot () const", ::yr::YRSA_22, uint8_t(0 | 0) },
        { "yr::Transform2D<>", "getLocalScale", "Vec () const", ::yr::YRSA_23, uint8_t(0 | 0) },
        { "yr::Transform2D<>", "getLocalShear", "Shear () const", ::yr::YRSA_24, uint8_t(0 | 0) },
        { "yr::Transform2D<>", "getGlobalPosition", "Vec () const", ::yr::YRSA_25, uint8_t(0 | 0) },
        { "yr::Transform2D<>", "getGlobalTransform", "Mat () const", ::yr::YRSA_26, uint8_t(0 | 0) },
        { "yr::Transform2D<>", "setLocalPosition", "void (const Vec &)", ::yr::YRSA_27, uint8_t(0 | 0) },
        { "yr::Transform2D<>", "addLocalPosition", "void (const Vec &)", ::yr::YRSA_28, uint8_t(0 | 0) },
        { "yr::Transform2D<>", "setLocalRotation", "void (const Rot &)", ::yr::YRSA_29, uint8_t(0 | 0) },
        { "yr::Transform2D<>", "addLocalRotation", "void (const Rot &)", ::yr::YRSA_30, uint8_t(0 | 0) },
        { "yr::Transform2D<>", "setLocalScale", "void (const Vec &)", ::yr::YRSA_31, uint8_t(0 | 0) },
        { "yr::Transform2D<>", "setLocalUniformScale", "void (float)", ::yr::YRSA_32, uint8_t(0 | 0) },
        { "yr::Transform2D<>", "setLocalShear", "void (const Shear &)", ::yr::YRSA_33, uint8_t(0 | 0) },
        { "yr::Transform2D<>", "setGlobalPosition", "bool (const Vec &)", ::yr::YRSA_34, uint8_t(0 | 0) },
        { "yr::Transform2D<>", "addGlobalPosition", "bool (const Vec &)", ::yr::YRSA_35, uint8_t(0 | 0) },
        { "yr::TransformTap<3>", "detach", "void ()", ::yr::YRSA_36, uint8_t(0 | 0) },
        { "yr::TransformTap<3>", "getGlobalTransform", "Mat () const", ::yr::YRSA_37, uint8_t(0 | 0) },
        { "yr::TransformTap<3>", "isDirty", "bool () const", ::yr::YRSA_38, uint8_t(0 | 0) },
        { "yr::TransformTap<2>", "detach", "void ()", ::yr::YRSA_39, uint8_t(0 | 0) },
        { "yr::TransformTap<2>", "getGlobalTransform", "Mat () const", ::yr::YRSA_40, uint8_t(0 | 0) },
        { "yr::TransformTap<2>", "isDirty", "bool () const", ::yr::YRSA_41, uint8_t(0 | 0) },
        { "yr::ScenePass", "create", "ScenePass (ViewSortOrder)", ::yr::YRSA_42, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::ScenePass", "isValid", "bool () const noexcept", ::yr::YRSA_43, uint8_t(0 | 0) },
        { "yr::ScenePass", "index", "uint32_t () const noexcept", ::yr::YRSA_44, uint8_t(0 | 0) },
        { "yr::ScenePass", "sortOrder", "ViewSortOrder () const noexcept", ::yr::YRSA_45, uint8_t(0 | 0) },
        { "yr::RenderItem3DBase", "getLocalBoundsKind", "SceneBounds () const noexcept", ::yr::YRSA_46, uint8_t(0 | 0) },
        { "yr::RenderItem3DBase", "setMotion", "bool (SceneMotion)", ::yr::YRSA_47, uint8_t(0 | 0) },
        { "yr::RenderItem3DBase", "getMotion", "SceneMotion () const noexcept", ::yr::YRSA_48, uint8_t(0 | 0) },
        { "yr::RenderItem3DBase", "setUserData", "void (const vec4 &) noexcept", ::yr::YRSA_49, uint8_t(0 | 0) },
        { "yr::RenderItem3DBase", "getUserData", "const vec4 &() const noexcept", ::yr::YRSA_50, uint8_t(0 | 0) },
        { "yr::RenderItem3DBase", "setRepresentativeColor", "bool (const vec3 &, const vec3 &)", ::yr::YRSA_51, uint8_t(0 | 0) },
        { "yr::RenderItem3DBase", "setGeometry", "void (const SceneGeometry &)", ::yr::YRSA_52, uint8_t(0 | 0) },
        { "yr::RenderItem3DBase", "getGeometry", "const SceneGeometry &() const noexcept", ::yr::YRSA_53, uint8_t(0 | 0) },
        { "yr::RenderItem3DBase", "setPassHidden", "bool (ScenePass, bool)", ::yr::YRSA_54, uint8_t(0 | 0) },
        { "yr::RenderItem3DBase", "getPassHidden", "bool (ScenePass) const noexcept", ::yr::YRSA_55, uint8_t(0 | 0) },
        { "yr::RenderItem3DBase", "setSortBias", "void (float) noexcept", ::yr::YRSA_56, uint8_t(0 | 0) },
        { "yr::RenderItem3DBase", "getSortBias", "float () const noexcept", ::yr::YRSA_57, uint8_t(0 | 0) },
        { "yr::SceneLightBase", "setType", "bool (LightType)", ::yr::YRSA_58, uint8_t(0 | 0) },
        { "yr::SceneLightBase", "getType", "LightType () const noexcept", ::yr::YRSA_59, uint8_t(0 | 0) },
        { "yr::SceneLightBase", "setColor", "bool (const vec3 &)", ::yr::YRSA_60, uint8_t(0 | 0) },
        { "yr::SceneLightBase", "getColor", "vec3 () const noexcept", ::yr::YRSA_61, uint8_t(0 | 0) },
        { "yr::SceneLightBase", "setIntensity", "bool (float)", ::yr::YRSA_62, uint8_t(0 | 0) },
        { "yr::SceneLightBase", "getIntensity", "float () const noexcept", ::yr::YRSA_63, uint8_t(0 | 0) },
        { "yr::SceneLightBase", "setRange", "bool (float)", ::yr::YRSA_64, uint8_t(0 | 0) },
        { "yr::SceneLightBase", "getRange", "float () const noexcept", ::yr::YRSA_65, uint8_t(0 | 0) },
        { "yr::SceneLightBase", "setSpotAngles", "bool (float, float)", ::yr::YRSA_66, uint8_t(0 | 0) },
        { "yr::SceneLightBase", "getInnerAngle", "float () const noexcept", ::yr::YRSA_67, uint8_t(0 | 0) },
        { "yr::SceneLightBase", "getOuterAngle", "float () const noexcept", ::yr::YRSA_68, uint8_t(0 | 0) },
        { "yr::SceneLightBase", "setMotion", "bool (SceneMotion)", ::yr::YRSA_69, uint8_t(0 | 0) },
        { "yr::SceneLightBase", "getMotion", "SceneMotion () const noexcept", ::yr::YRSA_70, uint8_t(0 | 0) },
        { "yr::SceneLightBase", "clearShadow", "void () noexcept", ::yr::YRSA_71, uint8_t(0 | 0) },
        { "yr::SceneLightBase", "setRayShadow", "void (bool) noexcept", ::yr::YRSA_72, uint8_t(0 | 0) },
        { "yr::SceneLightBase", "hasRayShadow", "bool () const noexcept", ::yr::YRSA_73, uint8_t(0 | 0) },
        { "yr::SceneLightBase", "setContactShadow", "bool (LightContactShadow)", ::yr::YRSA_74, uint8_t(0 | 0) },
        { "yr::SceneLightBase", "getContactShadow", "LightContactShadow () const noexcept", ::yr::YRSA_75, uint8_t(0 | 0) },
        { "yr::SceneLightBase", "getShadowCount", "uint32_t () const noexcept", ::yr::YRSA_76, uint8_t(0 | 0) },
        { "yr::SceneLightBase", "getShadowSlot", "const ShadowSlot &(uint32_t) const", ::yr::YRSA_77, uint8_t(0 | 0) },
        { "yr::SceneOccluderBase", "setBox", "bool (const vec4 &, const vec4 &)", ::yr::YRSA_78, uint8_t(0 | 0) },
        { "yr::SceneOccluderBase", "setQuad", "bool (const vec4 &, const vec2 &)", ::yr::YRSA_79, uint8_t(0 | 0) },
        { "yr::SceneOccluderBase", "setSphere", "bool (const vec4 &, float)", ::yr::YRSA_80, uint8_t(0 | 0) },
        { "yr::SceneOccluderBase", "getShape", "OccluderShape () const noexcept", ::yr::YRSA_81, uint8_t(0 | 0) },
        { "yr::SceneOccluderBase", "getCenter", "vec4 () const noexcept", ::yr::YRSA_82, uint8_t(0 | 0) },
        { "yr::SceneOccluderBase", "getHalfExtent", "vec4 () const noexcept", ::yr::YRSA_83, uint8_t(0 | 0) },
        { "yr::SceneOccluderBase", "getRadius", "float () const noexcept", ::yr::YRSA_84, uint8_t(0 | 0) },
        { "yr::SceneOccluderBase", "setMotion", "bool (SceneMotion)", ::yr::YRSA_85, uint8_t(0 | 0) },
        { "yr::SceneOccluderBase", "getMotion", "SceneMotion () const noexcept", ::yr::YRSA_86, uint8_t(0 | 0) },
        { "yr::Scene3DBase", "boundsKind", "SceneBounds () const noexcept", ::yr::YRSA_87, uint8_t(0 | 0) },
        { "yr::Scene3DBase", "instanceSet", "const ShaderResourceSet &(SceneMotion) const", ::yr::YRSA_88, uint8_t(0 | 0) },
        { "yr::Scene3DBase", "reserve", "void (SceneMotion, uint32_t)", ::yr::YRSA_89, uint8_t(0 | 0) },
        { "yr::Scene3DBase", "instanceRecords", "const StorageBuffer &() const noexcept", ::yr::YRSA_90, uint8_t(0 | 0) },
        { "yr::Scene3DBase", "instanceRecordBase", "uint32_t (SceneMotion) const noexcept", ::yr::YRSA_91, uint8_t(0 | 0) },
        { "yr::Scene3DBase", "setAmbient", "void (const vec3 &, const vec3 &)", ::yr::YRSA_92, uint8_t(0 | 0) },
        { "yr::Scene3DBase", "getAmbientSky", "vec3 () const noexcept", ::yr::YRSA_93, uint8_t(0 | 0) },
        { "yr::Scene3DBase", "getAmbientGround", "vec3 () const noexcept", ::yr::YRSA_94, uint8_t(0 | 0) },
        { "yr::View3D", "setPerspective", "void (float, float, float)", ::yr::YRSA_95, uint8_t(0 | 0) },
        { "yr::View3D", "setOrthographic", "void (float, float, float)", ::yr::YRSA_96, uint8_t(0 | 0) },
        { "yr::View3D", "setProjectionMatrix", "void (const cmat4 &)", ::yr::YRSA_97, uint8_t(0 | 0) },
        { "yr::View3D", "setEnabled", "void (bool)", ::yr::YRSA_98, uint8_t(0 | 0) },
        { "yr::View3D", "isEnabled", "bool () const noexcept", ::yr::YRSA_99, uint8_t(0 | 0) },
        { "yr::View3D", "setSortMode", "void (ViewSortMode, const vec3 &)", ::yr::YRSA_100, uint8_t(0 | 0) },
        { "yr::View3D", "getSortMode", "ViewSortMode () const noexcept", ::yr::YRSA_101, uint8_t(0 | 0) },
        { "yr::View3D", "setExposure", "void (float)", ::yr::YRSA_102, uint8_t(0 | 0) },
        { "yr::View3D", "getExposure", "float () const noexcept", ::yr::YRSA_103, uint8_t(0 | 0) },
        { "yr::View3D", "setToneMapCurve", "void (ToneMapCurve)", ::yr::YRSA_104, uint8_t(0 | 0) },
        { "yr::View3D", "getToneMapCurve", "ToneMapCurve () const noexcept", ::yr::YRSA_105, uint8_t(0 | 0) },
        { "yr::View3D", "cutHistory", "void () noexcept", ::yr::YRSA_106, uint8_t(0 | 0) },
        { "yr::View3D", "setJitter", "bool (bool, uint32_t)", ::yr::YRSA_107, uint8_t(0 | 0) },
        { "yr::View3D", "isJitterOn", "bool () const noexcept", ::yr::YRSA_108, uint8_t(0 | 0) },
        { "yr::View3D", "jitterSamples", "uint32_t () const noexcept", ::yr::YRSA_109, uint8_t(0 | 0) },
        { "yr::View3D", "isHistoryCut", "bool () const noexcept", ::yr::YRSA_110, uint8_t(0 | 0) },
        { "yr::View3D", "maxTargetSamples", "uint32_t () const", ::yr::YRSA_111, uint8_t(0 | 0) },
        { "yr::View3D", "getShadowAtlas", "const Texture &() const noexcept", ::yr::YRSA_112, uint8_t(0 | 0) },
        { "yr::View3D", "setLightsEnabled", "void (bool) noexcept", ::yr::YRSA_113, uint8_t(0 | 0) },
        { "yr::View3D", "areLightsEnabled", "bool () const noexcept", ::yr::YRSA_114, uint8_t(0 | 0) },
        { "yr::View3D", "setOcclusionEnabled", "void (bool) noexcept", ::yr::YRSA_115, uint8_t(0 | 0) },
        { "yr::View3D", "isOcclusionEnabled", "bool () const noexcept", ::yr::YRSA_116, uint8_t(0 | 0) },
        { "yr::View3D", "setOcclusionResolution", "bool (uint32_t, uint32_t)", ::yr::YRSA_117, uint8_t(0 | 0) },
        { "yr::View3D", "getOcclusionWidth", "uint32_t () const noexcept", ::yr::YRSA_118, uint8_t(0 | 0) },
        { "yr::View3D", "getOcclusionHeight", "uint32_t () const noexcept", ::yr::YRSA_119, uint8_t(0 | 0) },
        { "yr::View3D", "setOcclusionBudget", "void (uint32_t) noexcept", ::yr::YRSA_120, uint8_t(0 | 0) },
        { "yr::View3D", "getOcclusionBudget", "uint32_t () const noexcept", ::yr::YRSA_121, uint8_t(0 | 0) },
        { "yr::View3D", "setOcclusionMinSize", "bool (float)", ::yr::YRSA_122, uint8_t(0 | 0) },
        { "yr::View3D", "getOcclusionMinSize", "float () const noexcept", ::yr::YRSA_123, uint8_t(0 | 0) },
        { "yr::View3D", "setLightClustersEnabled", "bool (bool)", ::yr::YRSA_124, uint8_t(0 | 0) },
        { "yr::View3D", "areLightClustersEnabled", "bool () const noexcept", ::yr::YRSA_125, uint8_t(0 | 0) },
        { "yr::View3D", "setLightClusterGrid", "bool (uint32_t, uint32_t, float, float)", ::yr::YRSA_126, uint8_t(0 | 0) },
        { "yr::View3D", "getLightClusterTileSize", "uint32_t () const noexcept", ::yr::YRSA_127, uint8_t(0 | 0) },
        { "yr::View3D", "getLightClusterSlices", "uint32_t () const noexcept", ::yr::YRSA_128, uint8_t(0 | 0) },
        { "yr::View3D", "getLightClusterNear", "float () const noexcept", ::yr::YRSA_129, uint8_t(0 | 0) },
        { "yr::View3D", "getLightClusterFar", "float () const noexcept", ::yr::YRSA_130, uint8_t(0 | 0) },
        { "yr::View3D", "setLightClusterLimits", "bool (uint32_t, uint32_t)", ::yr::YRSA_131, uint8_t(0 | 0) },
        { "yr::View3D", "getLightClusterSceneLimit", "uint32_t () const noexcept", ::yr::YRSA_132, uint8_t(0 | 0) },
        { "yr::View3D", "getLightClusterMax", "uint32_t () const noexcept", ::yr::YRSA_133, uint8_t(0 | 0) },
        { "yr::View3D", "sceneCount", "uint32_t () const noexcept", ::yr::YRSA_134, uint8_t(0 | 0) },
        { "yr::View3D", "visibleLights", "const SceneLightBlock &(uint32_t) const", ::yr::YRSA_135, uint8_t(0 | 0) },
        { "yr::View3D", "viewSet", "const ShaderResourceSet &() const noexcept", ::yr::YRSA_136, uint8_t(0 | 0) },
        { "yr::View3D", "lightClusterViewSet", "const ShaderResourceSet &() const noexcept", ::yr::YRSA_137, uint8_t(0 | 0) },
        { "yr::View3D", "rayQueryViewSet", "const ShaderResourceSet &(uint32_t) const", ::yr::YRSA_138, uint8_t(0 | 0) },
        { "yr::View3D", "probeViewSet", "const ShaderResourceSet &() const noexcept", ::yr::YRSA_139, uint8_t(0 | 0) },
        { "yr::View3D", "rayShadowMaskViewSet", "const ShaderResourceSet &() const noexcept", ::yr::YRSA_140, uint8_t(0 | 0) },
        { "yr::View3D", "rayShadowMaskClusterViewSet", "const ShaderResourceSet &() const noexcept", ::yr::YRSA_141, uint8_t(0 | 0) },
        { "yr::View3D", "probeRayShadowMaskViewSet", "const ShaderResourceSet &() const noexcept", ::yr::YRSA_142, uint8_t(0 | 0) },
        { "yr::SceneAccelBuilder", "topLevel", "const AccelerationStructure &() const noexcept", ::yr::YRSA_143, uint8_t(0 | 0) },
        { "yr::SceneAccelBuilder", "setGeometryAccess", "void (SceneGeometryAccess)", ::yr::YRSA_144, uint8_t(0 | 0) },
        { "yr::SceneAccelBuilder", "getGeometryAccess", "SceneGeometryAccess () const noexcept", ::yr::YRSA_145, uint8_t(0 | 0) },
        { "yr::SceneAccelBuilder", "geometryPool", "const StorageBuffer &() const noexcept", ::yr::YRSA_146, uint8_t(0 | 0) },
        { "yr::SceneAccelBuilder", "geometryTable", "const StorageBuffer &() const noexcept", ::yr::YRSA_147, uint8_t(0 | 0) },
        { "yr::SceneLight2DBase", "setType", "bool (LightType)", ::yr::YRSA_148, uint8_t(0 | 0) },
        { "yr::SceneLight2DBase", "getType", "LightType () const noexcept", ::yr::YRSA_149, uint8_t(0 | 0) },
        { "yr::SceneLight2DBase", "setColor", "bool (const vec3 &)", ::yr::YRSA_150, uint8_t(0 | 0) },
        { "yr::SceneLight2DBase", "getColor", "const vec3 &() const noexcept", ::yr::YRSA_151, uint8_t(0 | 0) },
        { "yr::SceneLight2DBase", "setIntensity", "bool (float)", ::yr::YRSA_152, uint8_t(0 | 0) },
        { "yr::SceneLight2DBase", "getIntensity", "float () const noexcept", ::yr::YRSA_153, uint8_t(0 | 0) },
        { "yr::SceneLight2DBase", "setRange", "bool (float)", ::yr::YRSA_154, uint8_t(0 | 0) },
        { "yr::SceneLight2DBase", "getRange", "float () const noexcept", ::yr::YRSA_155, uint8_t(0 | 0) },
        { "yr::SceneLight2DBase", "setHeight", "bool (float)", ::yr::YRSA_156, uint8_t(0 | 0) },
        { "yr::SceneLight2DBase", "getHeight", "float () const noexcept", ::yr::YRSA_157, uint8_t(0 | 0) },
        { "yr::SceneLight2DBase", "setSpotAngles", "bool (float, float)", ::yr::YRSA_158, uint8_t(0 | 0) },
        { "yr::SceneLight2DBase", "getInnerAngle", "float () const noexcept", ::yr::YRSA_159, uint8_t(0 | 0) },
        { "yr::SceneLight2DBase", "getOuterAngle", "float () const noexcept", ::yr::YRSA_160, uint8_t(0 | 0) },
        { "yr::SceneLight2DBase", "setElevation", "bool (float)", ::yr::YRSA_161, uint8_t(0 | 0) },
        { "yr::SceneLight2DBase", "getElevation", "float () const noexcept", ::yr::YRSA_162, uint8_t(0 | 0) },
        { "yr::SceneLight2DBase", "setCastShadow", "void (bool) noexcept", ::yr::YRSA_163, uint8_t(0 | 0) },
        { "yr::SceneLight2DBase", "setSourceRadius", "bool (float)", ::yr::YRSA_164, uint8_t(0 | 0) },
        { "yr::SceneLight2DBase", "getSourceRadius", "float () const noexcept", ::yr::YRSA_165, uint8_t(0 | 0) },
        { "yr::SceneLight2DBase", "getCastShadow", "bool () const noexcept", ::yr::YRSA_166, uint8_t(0 | 0) },
        { "yr::RenderItem2DBase", "getLocalBoundsKind", "SceneBounds2D () const noexcept", ::yr::YRSA_167, uint8_t(0 | 0) },
        { "yr::RenderItem2DBase", "setMotion", "bool (SceneMotion)", ::yr::YRSA_168, uint8_t(0 | 0) },
        { "yr::RenderItem2DBase", "getMotion", "SceneMotion () const noexcept", ::yr::YRSA_169, uint8_t(0 | 0) },
        { "yr::RenderItem2DBase", "setUserData", "void (const vec4 &) noexcept", ::yr::YRSA_170, uint8_t(0 | 0) },
        { "yr::RenderItem2DBase", "getUserData", "const vec4 &() const noexcept", ::yr::YRSA_171, uint8_t(0 | 0) },
        { "yr::RenderItem2DBase", "setGeometry", "void (const SceneGeometry &)", ::yr::YRSA_172, uint8_t(0 | 0) },
        { "yr::RenderItem2DBase", "getGeometry", "const SceneGeometry &() const noexcept", ::yr::YRSA_173, uint8_t(0 | 0) },
        { "yr::RenderItem2DBase", "setPassHidden", "bool (ScenePass, bool)", ::yr::YRSA_174, uint8_t(0 | 0) },
        { "yr::RenderItem2DBase", "getPassHidden", "bool (ScenePass) const noexcept", ::yr::YRSA_175, uint8_t(0 | 0) },
        { "yr::RenderItem2DBase", "setSortBias", "void (float) noexcept", ::yr::YRSA_176, uint8_t(0 | 0) },
        { "yr::RenderItem2DBase", "getSortBias", "float () const noexcept", ::yr::YRSA_177, uint8_t(0 | 0) },
        { "yr::RenderItem2DBase", "setScissorRect", "void (int32_t, int32_t, uint32_t, uint32_t) noexcept", ::yr::YRSA_178, uint8_t(0 | 0) },
        { "yr::RenderItem2DBase", "clearScissorRect", "void () noexcept", ::yr::YRSA_179, uint8_t(0 | 0) },
        { "yr::RenderItem2DBase", "hasScissorRect", "bool () const noexcept", ::yr::YRSA_180, uint8_t(0 | 0) },
        { "yr::RenderItem2DBase", "getScissorRect", "ScissorRect2D () const noexcept", ::yr::YRSA_181, uint8_t(0 | 0) },
        { "yr::Scene2DBase", "boundsKind", "SceneBounds2D () const noexcept", ::yr::YRSA_182, uint8_t(0 | 0) },
        { "yr::Scene2DBase", "instanceSet", "const ShaderResourceSet &(SceneMotion) const", ::yr::YRSA_183, uint8_t(0 | 0) },
        { "yr::Scene2DBase", "reserve", "void (SceneMotion, uint32_t)", ::yr::YRSA_184, uint8_t(0 | 0) },
        { "yr::ShadowAtlas", "clearTarget", "void ()", ::yr::YRSA_185, uint8_t(0 | 0) },
        { "yr::ShadowAtlas", "viewCount", "uint32_t () const noexcept", ::yr::YRSA_186, uint8_t(0 | 0) },
        { "yr::View2D", "setEnabled", "void (bool)", ::yr::YRSA_187, uint8_t(0 | 0) },
        { "yr::View2D", "isEnabled", "bool () const noexcept", ::yr::YRSA_188, uint8_t(0 | 0) },
        { "yr::View2D", "setSortMode", "void (ViewSortMode2D, const vec2 &)", ::yr::YRSA_189, uint8_t(0 | 0) },
        { "yr::View2D", "getSortMode", "ViewSortMode2D () const noexcept", ::yr::YRSA_190, uint8_t(0 | 0) },
        { "yr::View2D", "sceneCount", "uint32_t () const noexcept", ::yr::YRSA_191, uint8_t(0 | 0) },
        { "yr::View2D", "scissorCulledCount", "uint32_t () const noexcept", ::yr::YRSA_192, uint8_t(0 | 0) },
        { "yr::View2D", "setHeightMargin", "bool (float)", ::yr::YRSA_193, uint8_t(0 | 0) },
        { "yr::View2D", "getHeightMargin", "float () const noexcept", ::yr::YRSA_194, uint8_t(0 | 0) },
        { "yr::View2D", "viewSet", "const ShaderResourceSet &() const noexcept", ::yr::YRSA_195, uint8_t(0 | 0) },
        { "yr::BuiltinShape", "isReserved", "bool (StringView)", ::yr::YRSA_196, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::StageCamera", "applyTo", "bool (View3D &) const", ::yr::YRSA_197, uint8_t(0 | 0) },
        { "yr::Material2DRef", "reset", "void ()", ::yr::YRSA_198, uint8_t(0 | 0) },
        { "yr::StageDraw2D", "hasScissor", "bool () const noexcept", ::yr::YRSA_199, uint8_t(0 | 0) },
        { "yr::StageDraw2D", "applyTo", "bool (RenderItem2DBase &) const", ::yr::YRSA_200, uint8_t(0 | 0) },
        { "yr::StageCamera2D", "applyTo", "bool (View2D &) const", ::yr::YRSA_201, uint8_t(0 | 0) },
        { "yr::StageCamera2D", "bindFollow", "void ()", ::yr::YRSA_202, uint8_t(0 | 0) },
        { "yr::StageScene2DContext", "editing", "bool () const noexcept", ::yr::YRSA_203, uint8_t(0 | 0) },
    };
    }

    extern const ScriptApiModule YRS_API_scene;
    const ScriptApiModule YRS_API_scene = { "scene", TYPES, 92, FIELDS, 183, FUNCTIONS, 204 };
}
