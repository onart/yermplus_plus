#ifndef YR_DEBUG_DRAW3D_H_
#define YR_DEBUG_DRAW3D_H_

// 3D 디버그 선·삼각형 그리기(spec-59 PJ2 축 11). 물리 밖에서도 씁니다(3D 물리 맥락 PhysicsWorld3D::setDebugDraw 가 Jolt 디버그 렌더러를
// 이것으로 넘김).
//
//   DebugDraw3D draw;
//   draw.create();                                   // 종류 하나(뒤→앞) 등록·셰이더·머티리얼 둘
//   view.addTarget(&node, 0, passes, n);             // passes 에 draw.pass() 를 넣음(노드 패스에는 깊이 타깃이 있어야 함)
//   draw.addTo(&scene);                              // 선·삼각형 항목 둘을 씬에
//   draw.clear(); draw.line(a, b, 0xFF00FF00u); …; draw.commit();   // 프레임(또는 스텝)마다 다시 모아 올림
//
// 좌표: 월드 좌표 그대로(항목은 항등 변환, 경계는 commit 이 모은 점의 AABB). 색: RGBA8(0xAABBGGRR, 셰이더에 그대로 — 선형 변환 없음).
// 그리기: 선은 정점 셰이더가 화면 1 픽셀 폭 사각형(삼각형 둘, 끝마다 반 픽셀 더)으로 펼침 — LINE_LIST 는 백엔드마다 래스터화가 달라 안 씀.
//   삼각형은 양면. 둘 다 알파 블렌드. 둘 다 깊이 시험(역 Z, GREATER — 앞에 있는 것에 가려짐)을 하고
//   깊이를 쓰지 않습니다. 같은 종류 안에서 삼각형 → 선 차례(우선순위 INT16_MAX, 보정 0·1).
// 메시: 갱신 가능 메시 둘(선·삼각형). 모은 정점이 용량을 넘으면 commit 이 두 배 용량으로 다시 만듭니다(줄이지 않음).
// 수명: 씬보다 먼저 사라지면 소멸자가 항목을 씬에서 뺍니다. 씬은 addTo 부터 removeFromScene·소멸까지 살아 있어야 합니다.
// 스레드: tick 스레드 전용.

#include <cstdint>

#include "yr_material.h"
#include "yr_scene.h"
#include "../core/yr_array.h"
#include "../math/yr_math.h"

namespace yr {

    class DebugDraw3D {
    public:
        /// 정점 하나(16 바이트): 위치 float×3 + RGBA8.
        struct Vertex {
            float x, y, z;
            uint32_t color;
        };
        /// 선 사각형 정점(32 바이트, commit 이 선분마다 여섯을 지음): 자기 끝점·다른 끝점·RGBA8·side(±1).
        struct LineVertex {
            float x, y, z;
            float ox, oy, oz;
            uint32_t color;
            float side;
        };

        DebugDraw3D() = default;
        ~DebugDraw3D();
        DebugDraw3D(const DebugDraw3D&) = delete;
        DebugDraw3D& operator=(const DebugDraw3D&) = delete;

        /// 종류(처음 한 번)·셰이더·머티리얼을 만듭니다. 이미 만들었으면 true. 실패하면 false(DEVICE_LOST 는 조용히, 그 밖에는 디버그에서 알림)이고
        /// 다시 부를 수 있습니다.
        bool create();
        bool isCreated() const noexcept { return lineMaterial_.hasPass(kind_); }
        /// 이 그리기의 종류(뒤→앞). 노드의 addTarget 목록에 넣습니다.
        const ScenePass& pass() const noexcept { return kind_; }

        /// 선·삼각형 항목을 scene 에 넣습니다(다른 씬에 있었으면 거기서 뺌). 만들기 전·scene nullptr 은 false.
        bool addTo(Scene3D<>* scene);
        /// 씬에서 뺍니다(없으면 아무것도 안 함).
        void removeFromScene();
        Scene3D<>* scene() const noexcept { return scene_; }

        /// 모은 것을 비웁니다(올린 것은 다음 commit 까지 그대로 그려짐).
        void clear() noexcept {
            lines_.clear();
            triangles_.clear();
        }
        void line(const vec3& a, const vec3& b, uint32_t color) {
            lines_.pushBack(Vertex{ a.x, a.y, a.z, color });
            lines_.pushBack(Vertex{ b.x, b.y, b.z, color });
        }
        void triangle(const vec3& a, const vec3& b, const vec3& c, uint32_t color) {
            triangles_.pushBack(Vertex{ a.x, a.y, a.z, color });
            triangles_.pushBack(Vertex{ b.x, b.y, b.z, color });
            triangles_.pushBack(Vertex{ c.x, c.y, c.z, color });
        }
        /// 모은 선 수·삼각형 수.
        uint32_t lineCount() const noexcept { return uint32_t(lines_.size() / 2); }
        uint32_t triangleCount() const noexcept { return uint32_t(triangles_.size() / 3); }
        const Array<Vertex>& lineVertices() const noexcept { return lines_; }
        const Array<Vertex>& triangleVertices() const noexcept { return triangles_; }

        /// 모은 것을 GPU 메시에 올리고 항목의 개수·경계를 맞춥니다. 만들기 전이면 false. 메시를 만들거나 올리기에 실패하면 false(그 항목은
        /// 그리지 않음).
        bool commit();

    private:
        template <class V>
        bool upload(const Array<V>& data, Mesh& mesh, uint32_t& capacity, RenderItem3D<>& item);

        ScenePass kind_;
        ShaderModule vertexShader_;
        ShaderModule lineShader_;
        ShaderModule fragmentShader_;
        Material lineMaterial_;
        Material triangleMaterial_;
        Array<Vertex> lines_;
        Array<Vertex> triangles_;
        Array<LineVertex> lineQuads_;
        Mesh lineMesh_;
        Mesh triangleMesh_;
        uint32_t lineCapacity_ = 0;
        uint32_t triangleCapacity_ = 0;
        RenderItem3D<> lineItem_;
        RenderItem3D<> triangleItem_;
        Scene3D<>* scene_ = nullptr;
    };
}

#endif // YR_DEBUG_DRAW3D_H_
