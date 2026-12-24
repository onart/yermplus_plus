// 게임 내보내기(tool/ouroboros/yr_tool_export.h — spec-17 T8) CPU 단위 시험. 파일은 %TEMP% 아래 이 시험의 폴더에 만들고 끝에 지웁니다.
//   exe 이름, 팩 표 확인(맞음·마법 수·크기·영역·항목), 오래된 구운 것(줄기 짝·depfile 짝·새 것은 조용), 팩 단계(copy — 저널·depfile 뺌,
//   자리 단계 실패, copy 없음 실패, 틀린 팩 실패), 도구 감지(android SDK·NDK·Studio / 웹 emsdk·PATH 의 emcc — 있음·없음 흉내),
//   프로젝트 파일의 새 칸(firstStage·export — 모르는 단계·칸, 쓰기는 기본과 다를 때만).
//   해석 단위(spec-51 JR5c): mode interpreted 읽기·쓰기, 참조 규칙(해석 단위는 engine 만, 남이 참조 못 함), writeScriptPack 이 쓴 팩을
//   checkPack·항목 표로 읽어 SCRIPT 원본 묶음 맞대기, 해석 단위 없으면 안 씀, 이미 팩이 있음·이름 겹침·폴더 없음은 실패.

#include "yr_tool_export.h"
#include "yr_tool_project.h"
#include "../../src/core/yr_pack_format.h"
#include "../../src/script/yr_script_bundle.h"

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

// yr_tool_game.cpp(GameModule::unload)가 부르는 엔진 함수 — 이 시험은 게임 DLL 을 올리지 않음
namespace yr::detail {
    void forgetModuleCode(const void*, size_t) {}
}

using yr::String;
using yr::StringView;
using yr::tool::ExportChain;
using yr::tool::ExportTargets;
using yr::tool::Project;
namespace fs = std::filesystem;

static int failures = 0, checks = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++failures; std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)

static fs::path dir;

static void put(const fs::path& p, const std::string& bytes) {
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    std::ofstream o(p, std::ios::binary | std::ios::trunc);
    o.write(bytes.data(), std::streamsize(bytes.size()));
}

static String u8(const fs::path& p) { return String(p.u8string().c_str()); }

// 묶음 하나·영역 하나·항목 하나("a/b" 4 바이트)인 맞는 팩
static std::string pack() {
    const char path[] = "a/b";
    const char data[] = "DATA";
    yr::PackFileHeader h{};
    h.magic = yr::PACK_FILE_MAGIC;
    h.version = yr::PACK_FILE_VERSION;
    h.bundleCount = 1;
    h.regionCount = 1;
    h.entryCount = 1;
    h.pathBytes = sizeof(path) + 2;   // 묶음 이름 "x" + NUL, 경로 + NUL
    const size_t tables = sizeof(h) + sizeof(yr::PackBundle) + sizeof(yr::PackRegion) + sizeof(yr::PackEntry) + h.pathBytes;
    h.fileSize = tables + 4;
    yr::PackBundle b{ 0, 1, 0, 1 };
    yr::PackRegion r{};
    r.codec = yr::PackCodec(0);
    r.bundle = 0;
    r.offset = tables;
    r.storedSize = r.rawSize = 4;
    yr::PackEntry e{};
    e.type = yr::AssetType(0);
    e.pathOffset = 2;
    e.pathLength = 3;
    e.region = 0;
    e.offset = 0;
    e.size = 4;
    std::string out;
    out.append(reinterpret_cast<const char*>(&h), sizeof(h));
    out.append(reinterpret_cast<const char*>(&b), sizeof(b));
    out.append(reinterpret_cast<const char*>(&r), sizeof(r));
    out.append(reinterpret_cast<const char*>(&e), sizeof(e));
    out.append("x\0", 2);
    out.append(path, sizeof(path));
    out.append(data, 4);
    return out;
}

int main() {
    char tmp[MAX_PATH];
    GetTempPathA(MAX_PATH, tmp);
    dir = fs::path(tmp) / ("yr_unit_export_" + std::to_string(GetCurrentProcessId()));
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);

    // ---- exe 이름
    CHECK(ExportChain::exeName(String("Sample")) == String("Sample"));
    CHECK(ExportChain::exeName(String("a:b*c?d<e>f|g\"h/i\\j")) == String("a_b_c_d_e_f_g_h_i_j"));
    CHECK(ExportChain::exeName(String("name. ")) == String("name"));
    CHECK(ExportChain::exeName(String("")) == String("game"));
    CHECK(ExportChain::exeName(String("...")) == String("game"));
    CHECK(ExportChain::exeName(String("\xea\xb2\x8c\xec\x9e\x84 1")) == String("\xea\xb2\x8c\xec\x9e\x84 1"));   // 한글은 그대로
    CHECK(ExportChain::exeName(String("a\tb")) == String("a_b"));

    // ---- 팩 표 확인
    {
        String why;
        const fs::path p = dir / "p.yrpack";
        const std::string good = pack();
        put(p, good);
        CHECK(ExportChain::checkPack(u8(p), &why));
        std::string bad = good;
        bad[0] = 'X';
        put(p, bad);
        CHECK(!ExportChain::checkPack(u8(p), &why) && why.find(StringView("not a pack")) != String::NPOS);
        put(p, good + "extra");
        CHECK(!ExportChain::checkPack(u8(p), &why) && why.find(StringView("size")) != String::NPOS);
        bad = good;
        const uint64_t outside = 1u << 20;   // 영역 자리를 파일 밖으로
        std::memcpy(&bad[sizeof(yr::PackFileHeader) + sizeof(yr::PackBundle) + 8], &outside, 8);
        put(p, bad);
        CHECK(!ExportChain::checkPack(u8(p), &why) && why.find(StringView("region")) != String::NPOS);
        bad = good;
        const uint32_t region = 7;   // 항목의 영역 번호가 없는 영역
        std::memcpy(&bad[sizeof(yr::PackFileHeader) + sizeof(yr::PackBundle) + sizeof(yr::PackRegion) + 12], &region, 4);
        put(p, bad);
        CHECK(!ExportChain::checkPack(u8(p), &why) && why.find(StringView("entry")) != String::NPOS);
        put(p, good.substr(0, 10));
        CHECK(!ExportChain::checkPack(u8(p), &why));
        CHECK(!ExportChain::checkPack(u8(dir / "none.yrpack"), &why));
    }

    // ---- 오래된 구운 것(P5)
    {
        const fs::path src = dir / "s" / "source", ast = dir / "s" / "assets";
        put(src / "m" / "rock.gltf", "g");
        put(ast / "m" / "rock.yrmodel", "b");
        put(src / "t" / "wood.png", "g");
        put(ast / "t" / "wood.ktx2", "b");
        put(src / "only.png", "g");   // 짝 없음
        put(ast / "p.yrpack", pack());
        put(src / "pin.txt", "g");
        const std::string dep = (ast / "p.yrpack").generic_u8string() + ": " + (src / "pin.txt").generic_u8string() + " \\\n " + (src / "m" / "rock.gltf").generic_u8string() + "\n";
        put(ast / "p.yrpack.d", dep);
        const auto now = fs::file_time_type::clock::now();
        for (const fs::path& f : { ast / "m" / "rock.yrmodel", ast / "t" / "wood.ktx2", ast / "p.yrpack" }) { fs::last_write_time(f, now - std::chrono::hours(2), ec); }
        fs::last_write_time(src / "m" / "rock.gltf", now - std::chrono::hours(1), ec);   // 구운 것보다 새로움
        fs::last_write_time(src / "t" / "wood.png", now - std::chrono::hours(3), ec);    // 더 오래됨 → 조용
        fs::last_write_time(src / "pin.txt", now - std::chrono::hours(3), ec);
        yr::Array<String> w;
        ExportChain::staleCheck(u8(ast), u8(src), &w);
        // rock 은 줄기 짝과 depfile 짝 둘, pin·wood 는 조용
        CHECK(w.size() == 2);
        CHECK(w.size() >= 1 && w[0].find(StringView("stale baked asset: ")) == 0);
        bool stem = false, depfile = false;
        for (const String& s : w) {
            stem = stem || s == String("stale baked asset: m/rock.yrmodel older than m/rock.gltf");
            depfile = depfile || (s.find(StringView("stale baked asset: p.yrpack older than ")) == 0 && s.find(StringView("rock.gltf")) != String::NPOS);
        }
        CHECK(stem && depfile);
        fs::last_write_time(src / "pin.txt", now, ec);
        w.clear();
        ExportChain::staleCheck(u8(ast), u8(src), &w);
        CHECK(w.size() == 3);
        w.clear();
        ExportChain::staleCheck(u8(ast), u8(dir / "nosource"), &w);   // 원본 폴더 없음: 줄기 짝 없음, depfile 짝은 그대로
        CHECK(w.size() == 2);
    }

    // ---- 팩 단계(P4)
    {
        const fs::path from = dir / "c" / "assets", to = dir / "c" / "out";
        put(from / "stages" / "demo.yrstage", "stage");
        put(from / "stages" / "demo.yrstage.journal", "j");
        put(from / "stages" / "prefabs" / "x.yrstage", "x");
        put(from / "p.yrpack", pack());
        put(from / "p.yrpack.d", "p.yrpack: a\n");
        put(from / "notes.d", "kept");   // 팩 depfile 이 아닌 .d 는 그대로
        String why;
        CHECK(ExportChain::runPackSteps(String("copy"), u8(from), u8(to), String("vulkan"), String(), nullptr, &why));
        CHECK(fs::is_regular_file(to / "stages" / "demo.yrstage") && fs::is_regular_file(to / "stages" / "prefabs" / "x.yrstage"));
        CHECK(fs::is_regular_file(to / "p.yrpack") && fs::is_regular_file(to / "notes.d"));
        CHECK(!fs::exists(to / "stages" / "demo.yrstage.journal") && !fs::exists(to / "p.yrpack.d"));
        fs::remove_all(to, ec);
        CHECK(!ExportChain::runPackSteps(String("copy,amalgamate"), u8(from), u8(to), String("vulkan"), String(), nullptr, &why) && why == String("Pack step not implemented yet: amalgamate"));
        fs::remove_all(to, ec);   // 앞 단계가 옮긴 것(사슬에서는 임시 자리째 지움)
        CHECK(!ExportChain::runPackSteps(String("stripUnused,copy"), u8(from), u8(to), String("vulkan"), String(), nullptr, &why) && why == String("Pack step not implemented yet: stripUnused"));
        CHECK(!fs::exists(to / "stages"));   // 자리 단계가 앞이면 아무것도 옮기지 않음
        CHECK(!ExportChain::runPackSteps(String(""), u8(from), u8(to), String("vulkan"), String(), nullptr, &why) && why.find(StringView("no copy step")) != String::NPOS);
        // stripShaders(spec-26): copy 뒤에만, 팩 도구가 없으면 실패. 실제 나누기는 unit/shaderstrip·tool/export 가 봄
        CHECK(!ExportChain::runPackSteps(String("stripShaders,copy"), u8(from), u8(to), String("vulkan"), String(), nullptr, &why) && why.find(StringView("needs copy")) != String::NPOS);
        fs::remove_all(to, ec);
        CHECK(!ExportChain::runPackSteps(String("copy,stripShaders"), u8(from), u8(to), String("vulkan"), u8(dir / "c" / "no_yr_pack.exe"), nullptr, &why) && why.find(StringView("pack tool not found")) != String::NPOS);
        fs::remove_all(to, ec);
        put(from / "p.yrpack", "broken");
        CHECK(!ExportChain::runPackSteps(String("copy"), u8(from), u8(to), String("vulkan"), String(), nullptr, &why) && why.find(StringView("pack")) != String::NPOS);
        CHECK(ExportChain::runPackSteps(String("copy"), u8(dir / "c" / "empty"), u8(dir / "c" / "out2"), String("vulkan"), String(), nullptr, &why));   // 없는 assets 는 빈 채로
    }

    // ---- 도구 감지(P6)
    {
        ExportTargets::Probe none;
        CHECK(!ExportTargets::android(none).found && !ExportTargets::web(none).found);
        CHECK(ExportTargets::android(none).detail.find(StringView("SDK not found")) != String::NPOS);
        const fs::path sdk = dir / "a" / "sdk";
        fs::create_directories(sdk / "platform-tools", ec);
        ExportTargets::Probe p;
        p.androidHome = u8(sdk);
        CHECK(!ExportTargets::android(p).found && ExportTargets::android(p).detail.find(StringView("NDK not found")) != String::NPOS);
        fs::create_directories(sdk / "ndk" / "27.0.1", ec);
        CHECK(ExportTargets::android(p).found);
        ExportTargets::Probe q;   // ANDROID_SDK_ROOT 만 · LOCALAPPDATA\Android\Sdk 만
        q.androidSdkRoot = u8(sdk);
        CHECK(ExportTargets::android(q).found);
        ExportTargets::Probe l;
        l.localAppData = u8(dir / "a" / "local");
        fs::create_directories(dir / "a" / "local" / "Android" / "Sdk" / "ndk-bundle", ec);
        CHECK(ExportTargets::android(l).found);
        l.androidHome = u8(dir / "a" / "missing");   // 없는 자리는 건너뜀
        CHECK(ExportTargets::android(l).found);
        l.programFiles = u8(dir / "a" / "pf");
        fs::create_directories(dir / "a" / "pf" / "Android" / "Android Studio", ec);
        CHECK(ExportTargets::android(l).detail.find(StringView("Android Studio not found")) == String::NPOS);

        ExportTargets::Probe w;
        w.emsdk = u8(dir / "w" / "emsdk");
        fs::create_directories(dir / "w" / "emsdk", ec);
        CHECK(!ExportTargets::web(w).found);   // emsdk.bat 없음
        put(dir / "w" / "emsdk" / "emsdk.bat", "@echo off");
        CHECK(ExportTargets::web(w).found);
        ExportTargets::Probe path;
        put(dir / "w" / "bin" / "emcc.bat", "@echo off");
        path.path = u8(dir / "nothing") + ";;" + u8(dir / "w" / "bin");
        CHECK(ExportTargets::web(path).found && ExportTargets::web(path).detail.find(StringView("emcc.bat")) != String::NPOS);
        path.path = u8(dir / "nothing");
        CHECK(!ExportTargets::web(path).found);
    }

    // ---- 프로젝트 파일의 새 칸
    {
        Project p;
        String why;
        CHECK(Project::parse(StringView("{\"version\":1}"), StringView("g"), &p, &why) == Project::Result::OK);
        CHECK(p.firstStage.empty() && p.exportFolder == String("export") && p.exportBackend.empty() && p.packSteps == String("copy,stripShaders"));
        CHECK(p.write().view().find(StringView("export")) == String::NPOS && p.write().view().find(StringView("firstStage")) == String::NPOS);
        const char* full = "{\"version\":1,\"firstStage\":\"stages/demo.yrstage\",\"export\":{\"folder\":\"out\",\"backend\":\"d3d12\",\"packSteps\":[\"copy\",\"amalgamate\"]}}";
        CHECK(Project::parse(StringView(full), StringView("g"), &p, &why) == Project::Result::OK);
        CHECK(p.firstStage == String("stages/demo.yrstage") && p.exportFolder == String("out") && p.exportBackend == String("d3d12"));
        CHECK(p.packSteps == String("copy,amalgamate"));
        Project back;
        CHECK(Project::parse(p.write().view(), StringView("g"), &back, &why) == Project::Result::OK);
        CHECK(back.packSteps == p.packSteps && back.exportFolder == p.exportFolder && back.exportBackend == p.exportBackend && back.firstStage == p.firstStage);
        CHECK(Project::parse(StringView("{\"export\":{\"packSteps\":[]}}"), StringView("g"), &p, &why) == Project::Result::OK && p.packSteps.empty());
        CHECK(Project::parse(StringView("{\"export\":{\"packSteps\":[\"zip\"]}}"), StringView("g"), &p, &why) == Project::Result::BAD_FIELD && why == String("export.packSteps zip"));
        CHECK(Project::parse(StringView("{\"export\":{\"packSteps\":\"copy\"}}"), StringView("g"), &p, &why) == Project::Result::BAD_FIELD);
        // 게임에 넣을 엔진 모듈(spec-61 Z2)
        CHECK(Project::parse(StringView("{\"export\":{\"modules\":[\"MIN2D\",\"AUDIO\"]}}"), StringView("g"), &p, &why) == Project::Result::OK && p.exportModules == String("MIN2D,AUDIO"));
        CHECK(p.packSteps == String("copy,stripShaders") && p.write().view().find(StringView("packSteps")) == String::NPOS);
        CHECK(Project::parse(p.write().view(), StringView("g"), &back, &why) == Project::Result::OK && back.exportModules == p.exportModules);
        CHECK(Project::parse(StringView("{\"version\":1}"), StringView("g"), &p, &why) == Project::Result::OK && p.exportModules.empty());
        CHECK(Project::parse(StringView("{\"export\":{\"modules\":[]}}"), StringView("g"), &p, &why) == Project::Result::BAD_FIELD && why == String("export.modules"));
        CHECK(Project::parse(StringView("{\"export\":{\"modules\":[\"audio\"]}}"), StringView("g"), &p, &why) == Project::Result::BAD_FIELD && why == String("export.modules audio"));
        CHECK(Project::parse(StringView("{\"export\":{\"modules\":\"ALL\"}}"), StringView("g"), &p, &why) == Project::Result::BAD_FIELD);
        CHECK(Project::parse(StringView("{\"export\":{\"zip\":true}}"), StringView("g"), &p, &why) == Project::Result::UNKNOWN_FIELD && why == String("export.zip"));
        CHECK(Project::parse(StringView("{\"export\":{\"folder\":\"\"}}"), StringView("g"), &p, &why) == Project::Result::BAD_FIELD);
        CHECK(Project::parse(StringView("{\"export\":[]}"), StringView("g"), &p, &why) == Project::Result::BAD_FIELD);
        CHECK(Project::parse(StringView("{\"firstStage\":\"\"}"), StringView("g"), &p, &why) == Project::Result::BAD_FIELD);
        p = Project();
        p.folder = "C:/p";
        CHECK(fs::u8path(p.exportPath().cStr()) == fs::path("C:/p/export").lexically_normal());
    }

    // ---- 프로젝트 파일의 "parts" 표(spec-37 JIa — 굽는 스크립트 부품의 주기·priority·reap)
    {
        Project p;
        String why;
        CHECK(Project::parse(StringView("{\"version\":1}"), StringView("g"), &p, &why) == Project::Result::OK && p.parts.empty());
        CHECK(p.write().view().find(StringView("parts")) == String::NPOS);   // 없으면 쓰지 않음
        const char* full = "{\"parts\":{\"Glow\":{\"period\":\"never\",\"priority\":5},\"Wave\":{\"period\":16,\"priority\":-2,\"reap\":\"SwapPop\"},\"Flat\":{}}}";
        CHECK(Project::parse(StringView(full), StringView("g"), &p, &why) == Project::Result::OK && p.parts.size() == 3);
        if (p.parts.size() == 3) {
            CHECK(p.parts[0].name == String("Glow") && p.parts[0].periodMS == Project::PERIOD_NEVER && p.parts[0].priority == 5 && p.parts[0].reap == 1);
            CHECK(p.parts[1].name == String("Wave") && p.parts[1].periodMS == 16 && p.parts[1].priority == -2 && p.parts[1].reap == 0);
            CHECK(p.parts[2].name == String("Flat") && p.parts[2].periodMS == 0 && p.parts[2].priority == 0 && p.parts[2].reap == 1);
        }
        // 왕복: 차례 그대로, 기본과 다른 칸만
        const String w = p.write();
        CHECK(w.view().find(StringView("\"never\"")) != String::NPOS && w.view().find(StringView("\"SwapPop\"")) != String::NPOS);
        CHECK(w.view().find(StringView("MarkCompact")) == String::NPOS);
        Project back;
        CHECK(Project::parse(w.view(), StringView("g"), &back, &why) == Project::Result::OK && back.parts.size() == 3);
        if (back.parts.size() == 3) {
            CHECK(back.parts[0].name == String("Glow") && back.parts[1].name == String("Wave") && back.parts[2].name == String("Flat"));
            CHECK(back.parts[0].periodMS == Project::PERIOD_NEVER && back.parts[1].periodMS == 16 && back.parts[1].priority == -2 && back.parts[1].reap == 0);
        }
        for (uint8_t r = 0; r < 4; ++r) {
            const String text = String("{\"parts\":{\"A\":{\"reap\":\"") + Project::REAP_NAMES[r] + "\"}}}";
            CHECK(Project::parse(text.view(), StringView("g"), &p, &why) == Project::Result::OK && p.parts.size() == 1 && p.parts[0].reap == r);
        }
        // 틀린 값
        CHECK(Project::parse(StringView("{\"parts\":[]}"), StringView("g"), &p, &why) == Project::Result::BAD_FIELD && why == String("parts"));
        CHECK(Project::parse(StringView("{\"parts\":{\"A\":1}}"), StringView("g"), &p, &why) == Project::Result::BAD_FIELD && why == String("parts.A"));
        CHECK(Project::parse(StringView("{\"parts\":{\"\":{}}}"), StringView("g"), &p, &why) == Project::Result::BAD_FIELD);
        CHECK(Project::parse(StringView("{\"parts\":{\"A\":{\"period\":-1}}}"), StringView("g"), &p, &why) == Project::Result::BAD_FIELD && why == String("parts.A.period"));
        CHECK(Project::parse(StringView("{\"parts\":{\"A\":{\"period\":1.5}}}"), StringView("g"), &p, &why) == Project::Result::BAD_FIELD);
        CHECK(Project::parse(StringView("{\"parts\":{\"A\":{\"period\":\"always\"}}}"), StringView("g"), &p, &why) == Project::Result::BAD_FIELD);
        CHECK(Project::parse(StringView("{\"parts\":{\"A\":{\"priority\":3000000000}}}"), StringView("g"), &p, &why) == Project::Result::BAD_FIELD && why == String("parts.A.priority"));
        CHECK(Project::parse(StringView("{\"parts\":{\"A\":{\"priority\":-2147483648}}}"), StringView("g"), &p, &why) == Project::Result::OK && p.parts[0].priority == INT32_MIN);
        CHECK(Project::parse(StringView("{\"parts\":{\"A\":{\"reap\":\"Sweep\"}}}"), StringView("g"), &p, &why) == Project::Result::BAD_FIELD && why == String("parts.A.reap"));
        CHECK(Project::parse(StringView("{\"parts\":{\"A\":{\"speed\":1}}}"), StringView("g"), &p, &why) == Project::Result::UNKNOWN_FIELD && why == String("parts.A.speed"));
    }

    // ---- 프로젝트 파일의 "units" 표(spec-37 JIb — 굽기 단위 = 폴더, 참조)
    {
        Project p;
        String why;
        CHECK(Project::parse(StringView("{\"version\":1}"), StringView("g"), &p, &why) == Project::Result::OK && p.units.empty());
        CHECK(p.write().view().find(StringView("units")) == String::NPOS);
        const char* full = "{\"units\":{\"game\":{\"folder\":\"code/game\",\"mode\":\"hard\",\"refs\":[\"engine\",\"lib\"]},\"lib\":{\"folder\":\"code/lib\"}}}";
        CHECK(Project::parse(StringView(full), StringView("g"), &p, &why) == Project::Result::OK && p.units.size() == 2);
        if (p.units.size() == 2) {
            CHECK(p.units[0].name == String("game") && p.units[0].folder == String("code/game") && p.units[0].refs.size() == 2);
            CHECK(p.units[0].refs.size() == 2 && p.units[0].refs[0] == String(Project::ENGINE_UNIT) && p.units[0].refs[1] == String("lib"));
            CHECK(p.units[1].name == String("lib") && p.units[1].refs.empty());
        }
        // 왕복: 차례 그대로, mode 는 늘 적음
        Project back;
        CHECK(Project::parse(p.write().view(), StringView("g"), &back, &why) == Project::Result::OK && back.units.size() == 2);
        if (back.units.size() == 2) {
            CHECK(back.units[0].name == String("game") && back.units[0].refs.size() == 2 && back.units[1].folder == String("code/lib"));
        }
        CHECK(p.write().view().find(StringView("\"mode\": \"hard\"")) != String::NPOS);
        // 틀린 값
        CHECK(Project::parse(StringView("{\"units\":[]}"), StringView("g"), &p, &why) == Project::Result::BAD_FIELD && why == String("units"));
        CHECK(Project::parse(StringView("{\"units\":{\"engine\":{\"folder\":\"x\"}}}"), StringView("g"), &p, &why) == Project::Result::BAD_FIELD && why == String("units.engine"));
        CHECK(Project::parse(StringView("{\"units\":{\"a\":{}}}"), StringView("g"), &p, &why) == Project::Result::BAD_FIELD && why == String("units.a.folder"));
        CHECK(Project::parse(StringView("{\"units\":{\"a\":{\"folder\":\"\"}}}"), StringView("g"), &p, &why) == Project::Result::BAD_FIELD && why == String("units.a.folder"));
        CHECK(Project::parse(StringView("{\"units\":{\"a\":{\"folder\":\"x\",\"mode\":\"soft\"}}}"), StringView("g"), &p, &why) == Project::Result::BAD_FIELD && why == String("units.a.mode"));
        CHECK(Project::parse(StringView("{\"units\":{\"a\":{\"folder\":\"x\",\"refs\":\"b\"}}}"), StringView("g"), &p, &why) == Project::Result::BAD_FIELD && why == String("units.a.refs"));
        CHECK(Project::parse(StringView("{\"units\":{\"a\":{\"folder\":\"x\",\"refs\":[\"b\"]}}}"), StringView("g"), &p, &why) == Project::Result::BAD_FIELD && why == String("units.a.refs b"));
        CHECK(Project::parse(StringView("{\"units\":{\"a\":{\"folder\":\"x\",\"refs\":[\"a\"]}}}"), StringView("g"), &p, &why) == Project::Result::BAD_FIELD && why == String("units.a.refs a"));
        CHECK(Project::parse(StringView("{\"units\":{\"a\":{\"folder\":\"x\",\"refs\":[\"b\"]},\"b\":{\"folder\":\"y\",\"refs\":[\"c\"]},\"c\":{\"folder\":\"z\",\"refs\":[\"a\"]}}}"),
                             StringView("g"), &p, &why) == Project::Result::BAD_FIELD && why == String("units.a.refs cycle"));
        CHECK(Project::parse(StringView("{\"units\":{\"a\":{\"folder\":\"x\",\"zip\":1}}}"), StringView("g"), &p, &why) == Project::Result::UNKNOWN_FIELD && why == String("units.a.zip"));
    }

    // ---- 해석 단위(spec-51 JR5c)
    {
        Project p;
        String why;
        const char* mixed = "{\"units\":{\"game\":{\"folder\":\"code/game\",\"refs\":[\"engine\"]},\"mods\":{\"folder\":\"code/mods\",\"mode\":\"interpreted\",\"refs\":[\"engine\"]}}}";
        CHECK(Project::parse(StringView(mixed), StringView("g"), &p, &why) == Project::Result::OK && p.units.size() == 2);
        if (p.units.size() == 2) { CHECK(!p.units[0].interpreted && p.units[1].interpreted); }
        Project back;
        CHECK(Project::parse(p.write().view(), StringView("g"), &back, &why) == Project::Result::OK && back.units.size() == 2);
        if (back.units.size() == 2) { CHECK(!back.units[0].interpreted && back.units[1].interpreted && back.units[1].refs.size() == 1); }
        CHECK(p.write().view().find(StringView("\"mode\": \"interpreted\"")) != String::NPOS && p.write().view().find(StringView("\"mode\": \"hard\"")) != String::NPOS);
        // 해석 단위가 다른 단위를 참조·다른 단위가 해석 단위를 참조 → 실패
        CHECK(Project::parse(StringView("{\"units\":{\"a\":{\"folder\":\"x\",\"mode\":\"interpreted\",\"refs\":[\"b\"]},\"b\":{\"folder\":\"y\"}}}"), StringView("g"), &p, &why) ==
              Project::Result::BAD_FIELD && why == String("units.a.refs b"));
        CHECK(Project::parse(StringView("{\"units\":{\"a\":{\"folder\":\"x\",\"refs\":[\"b\"]},\"b\":{\"folder\":\"y\",\"mode\":\"interpreted\"}}}"), StringView("g"), &p, &why) ==
              Project::Result::BAD_FIELD && why == String("units.a.refs b"));
        CHECK(Project::parse(StringView("{\"units\":{\"a\":{\"folder\":\"x\",\"mode\":\"interpreted\",\"refs\":[\"b\"]},\"b\":{\"folder\":\"y\",\"mode\":\"interpreted\"}}}"), StringView("g"), &p, &why) ==
              Project::Result::BAD_FIELD && why == String("units.a.refs b"));
        CHECK(Project::parse(StringView("{\"units\":{\"a\":{\"folder\":\"x\",\"mode\":1}}}"), StringView("g"), &p, &why) == Project::Result::BAD_FIELD && why == String("units.a.mode"));

        // writeScriptPack: 해석 단위 Mods(대문자 — 경로는 소문자로)의 .yrs 둘(하위 폴더 포함·차례는 글자 차례), .txt 는 뺌
        const fs::path proj = dir / "interp";
        put(proj / "project.yrproject", "{\"version\":1,\"units\":{\"game\":{\"folder\":\"code/game\"},\"Mods\":{\"folder\":\"code/mods\",\"mode\":\"interpreted\",\"refs\":[\"engine\"]}}}");
        put(proj / "code/game/hard.yrs", "namespace g;\n");
        put(proj / "code/mods/z.yrs", "namespace m;\npart Z { int32_t a = 1; }\n");
        put(proj / "code/mods/sub/a.yrs", "namespace m;\npart A { int32_t b = 2; }\n");
        put(proj / "code/mods/notes.txt", "x");
        const fs::path out = dir / "interp_out";
        fs::create_directories(out, ec);
        yr::Array<String> log;
        String error;
        yr::Array<String> written;
        CHECK(ExportChain::writeScriptPack(u8(proj / "project.yrproject"), u8(out), String(), &log, &error, &written));
        if (!error.empty()) { std::printf("  %s\n", error.cStr()); }
        CHECK(written.size() == 1 && written[0] == "Mods");   // game.json "scripts"(JR6d) — 프로젝트의 이름 그대로
        CHECK(log.size() == 1 && log[0].view().find(StringView("scripts/mods.yrscript")) != String::NPOS);
        const fs::path packPath = out / ExportChain::SCRIPT_PACK;
        CHECK(fs::is_regular_file(packPath, ec) && ExportChain::checkPack(u8(packPath), &error));
        // 표를 직접 읽어 SCRIPT 항목 하나 → 묶음
        std::ifstream in(packPath, std::ios::binary);
        const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        yr::PackFileHeader h{};
        if (bytes.size() >= sizeof(h)) { std::memcpy(&h, bytes.data(), sizeof(h)); }
        CHECK(h.entryCount == 1 && h.regionCount == 1 && h.bundleCount == 1 && h.fileSize == bytes.size());
        if (h.entryCount == 1 && h.regionCount == 1 && h.bundleCount == 1 && h.fileSize == bytes.size()) {
            yr::PackRegion r{};
            yr::PackEntry e{};
            std::memcpy(&r, bytes.data() + sizeof(h) + sizeof(yr::PackBundle), sizeof(r));
            std::memcpy(&e, bytes.data() + sizeof(h) + sizeof(yr::PackBundle) + sizeof(r), sizeof(e));
            const char* paths = bytes.data() + sizeof(h) + sizeof(yr::PackBundle) + sizeof(r) + sizeof(e);
            CHECK(e.type == yr::AssetType::SCRIPT && StringView(paths + e.pathOffset, e.pathLength) == "scripts/mods.yrscript" && r.codec == yr::PackCodec::NONE);
            CHECK(e.contentHash != 0 && r.offset + e.offset + e.size <= bytes.size());
            yr::ScriptBundle bundle;
            CHECK(bundle.read(bytes.data() + r.offset + e.offset, size_t(e.size)) && bundle.fileCount() == 2);
            if (bundle.fileCount() == 2) {
                CHECK(bundle.path(0) == "sub/a.yrs" && bundle.path(1) == "z.yrs");
                CHECK(bundle.text(0) == "namespace m;\npart A { int32_t b = 2; }\n" && bundle.text(1) == "namespace m;\npart Z { int32_t a = 1; }\n");
            }
            CHECK(!bundle.isSigned());
        }
        // 이미 팩이 있으면 실패(덮지 않음)
        error = String();
        CHECK(!ExportChain::writeScriptPack(u8(proj / "project.yrproject"), u8(out), String(), &log, &error) && !error.empty());
        // 해석 단위 없음 → 안 씀
        const fs::path plain = dir / "plain";
        put(plain / "project.yrproject", "{\"version\":1,\"units\":{\"game\":{\"folder\":\"code/game\"}}}");
        const fs::path plainOut = dir / "plain_out";
        fs::create_directories(plainOut, ec);
        CHECK(ExportChain::writeScriptPack(u8(plain / "project.yrproject"), u8(plainOut), String(), &log, &error) && !fs::exists(plainOut / ExportChain::SCRIPT_PACK, ec));
        CHECK(ExportChain::writeScriptPack(String(), u8(plainOut), String(), &log, &error));
        // 소문자로 겹치는 단위 이름·없는 폴더
        const fs::path clash = dir / "clash";
        put(clash / "project.yrproject", "{\"version\":1,\"units\":{\"Ab\":{\"folder\":\"a\",\"mode\":\"interpreted\"},\"ab\":{\"folder\":\"a\",\"mode\":\"interpreted\"}}}");
        put(clash / "a/x.yrs", "namespace q;\n");
        error = String();
        CHECK(!ExportChain::writeScriptPack(u8(clash / "project.yrproject"), u8(dir / "clash_out"), String(), &log, &error) && !error.empty());
        const fs::path missing = dir / "missing";
        put(missing / "project.yrproject", "{\"version\":1,\"units\":{\"m\":{\"folder\":\"nowhere\",\"mode\":\"interpreted\"}}}");
        error = String();
        CHECK(!ExportChain::writeScriptPack(u8(missing / "project.yrproject"), u8(dir / "missing_out"), String(), &log, &error) && !error.empty());
        error = String();
        CHECK(!ExportChain::writeScriptPack(u8(dir / "no_such" / "project.yrproject"), u8(dir / "x_out"), String(), &log, &error) && !error.empty());

        // 서명(JR5d): 씨앗 파일 32 바이트 → 묶음마다 서명, 그 씨앗의 공개 키로 verify
        uint8_t seed[32];
        for (uint32_t i = 0; i < 32; i++) { seed[i] = uint8_t(i * 3 + 5); }
        put(dir / "keys/seed.bin", std::string(reinterpret_cast<const char*>(seed), 32));
        put(dir / "keys/short.bin", std::string(reinterpret_cast<const char*>(seed), 31));
        const fs::path signedOut = dir / "signed_out";
        fs::create_directories(signedOut, ec);
        log.clear();
        error = String();
        CHECK(ExportChain::writeScriptPack(u8(proj / "project.yrproject"), u8(signedOut), u8(dir / "keys/seed.bin"), &log, &error));
        if (!error.empty()) { std::printf("  %s\n", error.cStr()); }
        CHECK(log.size() == 1 && log[0].view().find(StringView("signed")) != String::NPOS);
        {
            const fs::path sp = signedOut / ExportChain::SCRIPT_PACK;
            CHECK(ExportChain::checkPack(u8(sp), &error));
            std::ifstream sin(sp, std::ios::binary);
            const std::string sb((std::istreambuf_iterator<char>(sin)), std::istreambuf_iterator<char>());
            yr::PackFileHeader sh{};
            if (sb.size() >= sizeof(sh)) { std::memcpy(&sh, sb.data(), sizeof(sh)); }
            CHECK(sh.entryCount == 1 && sh.regionCount == 1 && sh.fileSize == sb.size());
            if (sh.entryCount == 1 && sh.regionCount == 1 && sh.bundleCount == 1 && sh.fileSize == sb.size()) {
                yr::PackRegion r{};
                yr::PackEntry e{};
                std::memcpy(&r, sb.data() + sizeof(sh) + sizeof(yr::PackBundle), sizeof(r));
                std::memcpy(&e, sb.data() + sizeof(sh) + sizeof(yr::PackBundle) + sizeof(r), sizeof(e));
                yr::ScriptBundle bundle;
                CHECK(r.offset + e.offset + e.size <= sb.size() && bundle.read(sb.data() + r.offset + e.offset, size_t(e.size)) && bundle.fileCount() == 2);
                CHECK(bundle.isSigned() && bundle.verify(yr::ScriptBundle::publicKey(seed)));
                uint8_t other[32] = {};
                CHECK(!bundle.verify(yr::ScriptBundle::publicKey(other)));
            }
        }
        // 씨앗 파일이 32 바이트가 아니거나 없으면 실패(팩을 쓰지 않음), 해석 단위가 없으면 씨앗을 보지 않음
        const fs::path badOut = dir / "bad_key_out";
        fs::create_directories(badOut, ec);
        error = String();
        CHECK(!ExportChain::writeScriptPack(u8(proj / "project.yrproject"), u8(badOut), u8(dir / "keys/short.bin"), &log, &error) && !error.empty());
        error = String();
        CHECK(!ExportChain::writeScriptPack(u8(proj / "project.yrproject"), u8(badOut), u8(dir / "keys/none.bin"), &log, &error) && !error.empty());
        CHECK(!fs::exists(badOut / ExportChain::SCRIPT_PACK, ec));
        CHECK(ExportChain::writeScriptPack(u8(plain / "project.yrproject"), u8(plainOut), u8(dir / "keys/none.bin"), &log, &error));

        // 권한 정책(spec-51 「JR 남은 것」): permissions·scriptSigners 읽기·왕복·틀린 꼴, signed 단위는 scriptKey 의 공개 키가 목록에 있어야 내보냄
        const yr::ScriptKey pub = yr::ScriptBundle::publicKey(seed);
        std::string hex;
        for (uint8_t b : pub.bytes) {
            const char* digits = "0123456789abcdef";
            hex.push_back(digits[b >> 4]);
            hex.push_back(digits[b & 15]);
        }
        const std::string policyText = "{\"version\":1,\"scriptSigners\":[\"" + hex + "\"],\"units\":{"
            "\"Mods\":{\"folder\":\"code/mods\",\"mode\":\"interpreted\",\"permissions\":{\"base\":\"delivered\",\"signed\":true,\"steps\":9}},"
            "\"free\":{\"folder\":\"code/mods\",\"mode\":\"interpreted\"}}}";
        why = String();
        CHECK(Project::parse(StringView(policyText.data(), policyText.size()), StringView("g"), &p, &why) == Project::Result::OK);
        if (!why.empty()) { std::printf("  %s\n", why.cStr()); }
        {
            const yr::ScriptPermissions mods = p.scriptPolicy.permissionsFor("Mods"), free = p.scriptPolicy.permissionsFor("free");
            CHECK(mods.outside && mods.limits.steps == 9 && mods.signers.size() == 1 && mods.signers[0] == pub);
            CHECK(!free.outside && free.signers.empty() && p.scriptSigners.size() == 1 && p.units.size() == 2 && !p.units[0].permissions.empty() && p.units[1].permissions.empty());
            Project again;
            CHECK(Project::parse(p.write().view(), StringView("g"), &again, &why) == Project::Result::OK && again.scriptSigners.size() == 1
                  && again.scriptPolicy.permissionsFor("Mods").limits.steps == 9 && again.scriptPolicy.permissionsFor("Mods").signers.size() == 1);
            CHECK(p.write().view().find(StringView("\"scriptSigners\"")) != String::NPOS && p.write().view().find(StringView("\"permissions\"")) != String::NPOS);
        }
        CHECK(Project::parse(StringView("{\"units\":{\"a\":{\"folder\":\"x\",\"permissions\":{}}}}"), StringView("g"), &p, &why) == Project::Result::BAD_FIELD);   // 굽기 단위
        CHECK(Project::parse(StringView("{\"units\":{\"a\":{\"folder\":\"x\",\"mode\":\"interpreted\",\"permissions\":[]}}}"), StringView("g"), &p, &why) == Project::Result::BAD_FIELD);
        CHECK(Project::parse(StringView("{\"units\":{\"a\":{\"folder\":\"x\",\"mode\":\"interpreted\",\"permissions\":{\"zip\":1}}}}"), StringView("g"), &p, &why) == Project::Result::BAD_FIELD && !why.empty());
        CHECK(Project::parse(StringView("{\"units\":{\"a\":{\"folder\":\"x\",\"mode\":\"interpreted\",\"permissions\":{\"signed\":true}}}}"), StringView("g"), &p, &why) == Project::Result::BAD_FIELD);
        CHECK(Project::parse(StringView("{\"scriptSigners\":\"x\"}"), StringView("g"), &p, &why) == Project::Result::BAD_FIELD);
        CHECK(Project::parse(StringView("{\"scriptSigners\":[\"abcd\"]}"), StringView("g"), &p, &why) == Project::Result::BAD_FIELD);
        const fs::path pol = dir / "policy";
        put(pol / "project.yrproject", policyText);
        put(pol / "code/mods/z.yrs", "namespace m;\npart Z { int32_t a = 1; }\n");
        uint8_t otherSeed[32];
        for (uint32_t i = 0; i < 32; i++) { otherSeed[i] = uint8_t(200 - i); }
        put(dir / "keys/other.bin", std::string(reinterpret_cast<const char*>(otherSeed), 32));
        error = String();
        CHECK(!ExportChain::writeScriptPack(u8(pol / "project.yrproject"), u8(dir / "pol_a"), String(), &log, &error) && error.view().find(StringView("scriptKey")) != String::NPOS);
        error = String();
        CHECK(!ExportChain::writeScriptPack(u8(pol / "project.yrproject"), u8(dir / "pol_b"), u8(dir / "keys/other.bin"), &log, &error) && error.view().find(StringView("scriptSigners")) != String::NPOS);
        CHECK(!fs::exists(dir / "pol_a" / ExportChain::SCRIPT_PACK, ec) && !fs::exists(dir / "pol_b" / ExportChain::SCRIPT_PACK, ec));
        fs::create_directories(dir / "pol_c", ec);
        error = String();
        CHECK(ExportChain::writeScriptPack(u8(pol / "project.yrproject"), u8(dir / "pol_c"), u8(dir / "keys/seed.bin"), &log, &error));
        if (!error.empty()) { std::printf("  %s\n", error.cStr()); }
    }

    fs::remove_all(dir, ec);
    std::printf("export: %d/%d\n", checks - failures, checks);
    return failures ? 1 : 0;
}
