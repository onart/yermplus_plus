#include "yr_update_profile.h"
#include "yr_algorithm.h"
#include "yr_app.h"
#include "yr_log.h"

#include <cstdio>

// ECS update 프로파일(spec-45 V)의 질의·로그·스위치. 기록·쌓기·접기는 yr_generic_update.cpp(Manager 옆).

namespace yr {

    UpdateProfile Context::updateProfile(UpdateProfileSort sort, size_t top) {
        UpdateProfile out;
#if !YR_UPDATE_PROFILE
        (void)sort; (void)top;
        out.reason = UpdateProfileReason::BUILD_OFF;
#else
        if (!detail::updateProfileOn) {
            out.reason = UpdateProfileReason::DISABLED;
            return out;
        }
        const Array<detail::UpdateProfileRecord*>& records = detail::updateProfileRecords();
        // 정렬 열쇠와 기록 순(같을 때)을 곁에 두고 줄을 세운 뒤 옮깁니다.
        struct Row { double key; size_t order; UpdateProfileEntry e; };
        Array<Row> rows;
        rows.reserve(records.size());
        for (size_t i = 0; i < records.size(); ++i) {
            const detail::UpdateProfileRecord* r = records[i];
            Row row{ 0, i, {} };
            UpdateProfileEntry& e = row.e;
            const char* name = detail::updateProfileName(r->typeId);
            e.name = name ? name : r->typeName.cStr();
            e.periodMS = r->periodMS;
            e.priority = r->priority;
            e.time = Duration::ns(int64_t(r->time + 0.5));
            e.runTime = Duration::ns(int64_t(r->runTime + 0.5));
            e.peak = Duration::ns(r->peakCur > r->peakPrev ? r->peakCur : r->peakPrev);
            e.runsPerTick = float(r->runsPerTick);
            if (r->stats) {
                size_t s[3] = { 0, 0, 0 };
                r->stats(s);
                e.live = s[0]; e.slots = s[1]; e.tombs = s[2];
            }
            switch (sort) {
            case UpdateProfileSort::TIME:           row.key = r->time; break;
            case UpdateProfileSort::COUNT:          row.key = double(e.live); break;
            case UpdateProfileSort::TIME_PER_COUNT: row.key = e.live ? r->time / double(e.live) : r->time; break;
            }
            rows.pushBack(row);
        }
        yr::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) { return a.key != b.key ? a.key > b.key : a.order < b.order; });
        const size_t n = top && top < rows.size() ? top : rows.size();
        out.entries.reserve(n);
        for (size_t i = 0; i < n; ++i) { out.entries.pushBack(rows[i].e); }
#endif
        return out;
    }

    void Context::logUpdateProfile(UpdateProfileSort sort, size_t top) {
        const UpdateProfile p = updateProfile(sort, top);
        static const char* const sortNames[] = { "TIME", "COUNT", "TIME_PER_COUNT" };
        static const char* const reasonNames[] = { "NONE", "BUILD_OFF", "DISABLED" };
        if (p.reason != UpdateProfileReason::NONE) {
            YR_LOG("update profile: none (%s)\n", reasonNames[size_t(p.reason)]);
            return;
        }
        YR_LOG("update profile (sort %s, %zu rows): time/tick  run  peak [us]  runs/tick  live/slots/tombs  period  priority  name\n",
               sortNames[size_t(sort)], p.entries.size());
        for (const UpdateProfileEntry& e : p.entries) {
            char period[16];
            if (e.periodMS == ~0u) { std::snprintf(period, sizeof(period), "never"); }
            else if (e.periodMS == 0) { std::snprintf(period, sizeof(period), "frame"); }
            else { std::snprintf(period, sizeof(period), "%ums", unsigned(e.periodMS)); }
            YR_LOG("  %10.2f %10.2f %10.2f  %6.2f  %zu/%zu/%zu  %s  %d  %s\n",
                   double(e.time.nanoseconds()) / 1000.0, double(e.runTime.nanoseconds()) / 1000.0, double(e.peak.nanoseconds()) / 1000.0,
                   double(e.runsPerTick), e.live, e.slots, e.tombs, period, e.priority, e.name);
        }
    }

    void Context::setUpdateProfile(bool on) {
#if YR_UPDATE_PROFILE
        if (on && !detail::updateProfileOn) { detail::resetUpdateProfile(); }   // 끈 동안의 낡은 값 없이 새로 쌓음
        detail::updateProfileOn = on;
#else
        (void)on;
#endif
    }

    void Context::setUpdateProfileSpan(uint32_t ticks) {
#if YR_UPDATE_PROFILE
        detail::setUpdateProfileSpan(ticks);
#else
        (void)ticks;
#endif
    }
}
