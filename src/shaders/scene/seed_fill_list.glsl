// 산재 시드 보간(SeedFill, yr_seed_fill_gpu.h, spec-47 SI)의 픽셀 후보 목록. 목록은 픽셀마다 cap 칸의 시드 번호(= 시드 픽셀의 y·너비 + x,
// 빈 칸 SEED_FILL_EMPTY)이고 (거리 제곱, 번호) 오름차순입니다 — CPU 정답(yr_seed_fill.cpp NearestList)과 같은 차례라 같은 후보면 같은 합 차례.
// 거리 제곱은 uint(한 변 16384 이하라 넘치지 않음).
const uint SEED_FILL_EMPTY = 0xFFFFFFFFu;
const int SEED_FILL_MAX = 9;   // SeedFillParams::MAX_K + 1

uint seedFillD2[SEED_FILL_MAX];
uint seedFillId[SEED_FILL_MAX];
int seedFillCount;

/// 픽셀 p 에서 시드 id 까지 거리 제곱.
uint seedFillDistance2(ivec2 p, uint id, int width) {
    ivec2 s = ivec2(int(id % uint(width)), int(id / uint(width)));
    ivec2 d = s - p;
    return uint(d.x * d.x + d.y * d.y);
}

/// 목록에 넣음: 같은 번호가 있으면 버림, 차 있으면 가장 먼 것보다 가까울 때만 그것을 밀어냄.
void seedFillInsert(uint d2, uint id, int cap) {
    for (int i = 0; i < seedFillCount; ++i) {
        if (seedFillId[i] == id) { return; }
    }
    if (seedFillCount == cap) {
        uint ld = seedFillD2[cap - 1];
        if (d2 > ld || (d2 == ld && id > seedFillId[cap - 1])) { return; }
        seedFillCount = cap - 1;
    }
    int i = seedFillCount;
    while (i > 0 && (seedFillD2[i - 1] > d2 || (seedFillD2[i - 1] == d2 && seedFillId[i - 1] > id))) {
        seedFillD2[i] = seedFillD2[i - 1];
        seedFillId[i] = seedFillId[i - 1];
        --i;
    }
    seedFillD2[i] = d2;
    seedFillId[i] = id;
    ++seedFillCount;
}
