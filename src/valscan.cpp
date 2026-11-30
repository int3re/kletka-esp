#include "valscan.h"

#include <emmintrin.h>

#include <cstring>
#include <limits>
#include <thread>

namespace {

constexpr size_t CHUNK = 16u << 20;          // кусок региона на одно чтение
constexpr size_t MAX_RESULTS = 20'000'000;   // больше — «сузь поиск» (иначе гигабайты кандидатов)

int worker_count() {
    const unsigned hc = std::thread::hardware_concurrency();
    return int(std::clamp(hc ? hc : 4u, 2u, 12u));
}

template <class F>
void parallel(int n, F&& f) {
    std::vector<std::thread> th;
    for (int k = 0; k < n; ++k) th.emplace_back(f, k);
    for (auto& t : th) t.join();
}

// Совпадения в блоке памяти: SSE2 по 16 байт, ветвление только на находках.
// NaN и бесконечности отсекаются сами: |NaN - t| <= eps и |inf - t| <= eps ложны.
template <class Push>
void scan_block(VType type, const uint8_t* p, size_t n, double target, double eps, Push&& push) {
    size_t i = 0;
    if (type == VType::F32) {
        const __m128 t = _mm_set1_ps(float(target)), e = _mm_set1_ps(float(eps));
        const __m128 absm = _mm_castsi128_ps(_mm_set1_epi32(0x7fffffff));
        for (; i + 64 <= n; i += 64) {   // 16 чисел за итерацию
            const __m128 m0 = _mm_cmple_ps(_mm_and_ps(_mm_sub_ps(_mm_loadu_ps((const float*)(p + i)), t), absm), e);
            const __m128 m1 = _mm_cmple_ps(_mm_and_ps(_mm_sub_ps(_mm_loadu_ps((const float*)(p + i + 16)), t), absm), e);
            const __m128 m2 = _mm_cmple_ps(_mm_and_ps(_mm_sub_ps(_mm_loadu_ps((const float*)(p + i + 32)), t), absm), e);
            const __m128 m3 = _mm_cmple_ps(_mm_and_ps(_mm_sub_ps(_mm_loadu_ps((const float*)(p + i + 48)), t), absm), e);
            if (!_mm_movemask_ps(_mm_or_ps(_mm_or_ps(m0, m1), _mm_or_ps(m2, m3)))) continue;
            const int mm[4] = {_mm_movemask_ps(m0), _mm_movemask_ps(m1), _mm_movemask_ps(m2), _mm_movemask_ps(m3)};
            for (int q = 0; q < 4; ++q)
                for (int k = 0; k < 4; ++k)
                    if (mm[q] >> k & 1) {
                        float v;
                        memcpy(&v, p + i + q * 16 + k * 4, 4);
                        if (!push(i + q * 16 + k * 4, double(v))) return;
                    }
        }
        for (; i + 4 <= n; i += 4) {
            float v;
            memcpy(&v, p + i, 4);
            if (std::fabs(double(v) - target) <= eps && !push(i, double(v))) return;
        }
    } else if (type == VType::I32) {
        const __m128i t = _mm_set1_epi32(int32_t(std::lround(target)));
        for (; i + 64 <= n; i += 64) {
            const __m128i m0 = _mm_cmpeq_epi32(_mm_loadu_si128((const __m128i*)(p + i)), t);
            const __m128i m1 = _mm_cmpeq_epi32(_mm_loadu_si128((const __m128i*)(p + i + 16)), t);
            const __m128i m2 = _mm_cmpeq_epi32(_mm_loadu_si128((const __m128i*)(p + i + 32)), t);
            const __m128i m3 = _mm_cmpeq_epi32(_mm_loadu_si128((const __m128i*)(p + i + 48)), t);
            if (!_mm_movemask_epi8(_mm_or_si128(_mm_or_si128(m0, m1), _mm_or_si128(m2, m3)))) continue;
            for (size_t k = 0; k < 64; k += 4) {
                int32_t v;
                memcpy(&v, p + i + k, 4);
                if (v == int32_t(std::lround(target)) && !push(i + k, double(v))) return;
            }
        }
        for (; i + 4 <= n; i += 4) {
            int32_t v;
            memcpy(&v, p + i, 4);
            if (v == int32_t(std::lround(target)) && !push(i, double(v))) return;
        }
    } else {
        const __m128d t = _mm_set1_pd(target), e = _mm_set1_pd(eps);
        const __m128d absm = _mm_castsi128_pd(_mm_set1_epi64x(0x7fffffffffffffffLL));
        for (; i + 64 <= n; i += 64) {   // 8 чисел за итерацию
            __m128d any = _mm_setzero_pd();
            for (int q = 0; q < 4; ++q)
                any = _mm_or_pd(any, _mm_cmple_pd(_mm_and_pd(_mm_sub_pd(_mm_loadu_pd((const double*)(p + i + q * 16)), t), absm), e));
            if (!_mm_movemask_pd(any)) continue;
            for (size_t k = 0; k < 64; k += 8) {
                double v;
                memcpy(&v, p + i + k, 8);
                if (std::fabs(v - target) <= eps && !push(i + k, v)) return;
            }
        }
        for (; i + 8 <= n; i += 8) {
            double v;
            memcpy(&v, p + i, 8);
            if (std::fabs(v - target) <= eps && !push(i, v)) return;
        }
    }
}

}  // namespace

double ValueScanner::decode(const uint8_t* p) const {
    switch (type_) {
    case VType::F32: {
        float v;
        memcpy(&v, p, 4);
        return v;
    }
    case VType::I32: {
        int32_t v;
        memcpy(&v, p, 4);
        return v;
    }
    default: {
        double v;
        memcpy(&v, p, 8);
        return v;
    }
    }
}

void ValueScanner::reset() {
    addrs_.clear();
    vals_.clear();
    active_ = false;
    progress = 0;
}

size_t ValueScanner::first_scan(double target, double eps) {
    const double t0 = now_s();
    progress = 0;
    // все записываемые регионы, порезанные на куски по 16 МБ
    std::vector<std::pair<uint64_t, size_t>> work;
    uint64_t total = 0;
    for (auto [b, s] : p_.rw_regions(false, std::numeric_limits<size_t>::max(), true))
        for (size_t off = 0; off < s; off += CHUNK) {
            work.emplace_back(b + off, std::min(CHUNK, s - off));
            total += std::min(CHUNK, s - off);
        }
    const bool is_int = type_ == VType::I32;
    const double itarget = std::round(target);
    std::atomic<size_t> next{0}, found{0};
    std::atomic<uint64_t> done{0};
    const int nw = worker_count();
    std::vector<std::vector<std::pair<uint64_t, double>>> res(nw);
    parallel(nw, [&](int w) {
        std::vector<uint8_t> buf(CHUNK);
        auto scan = [&](uint64_t base, const uint8_t* p, size_t n) {
            auto& out = res[w];
            scan_block(type_, p, n, is_int ? itarget : target, eps, [&](size_t off, double v) {
                if (found.fetch_add(1, std::memory_order_relaxed) >= MAX_RESULTS) return false;
                out.emplace_back(base + off, v);
                return true;
            });
        };
        for (size_t k; (k = next.fetch_add(1)) < work.size();) {
            auto [b, s] = work[k];
            if (p_.read(b, buf.data(), s)) {
                scan(b, buf.data(), s);
            } else {   // кусок частично недоступен — читаем по мегабайту
                for (size_t off = 0; off < s; off += 1u << 20) {
                    const size_t n = std::min<size_t>(1u << 20, s - off);
                    if (p_.read(b + off, buf.data(), n)) scan(b + off, buf.data(), n);
                }
            }
            done += s;
            progress = float(double(done) / double(std::max<uint64_t>(1, total)));
        }
    });
    std::vector<std::pair<uint64_t, double>> all;
    size_t cnt = 0;
    for (auto& r : res) cnt += r.size();
    all.reserve(cnt);
    for (auto& r : res) all.insert(all.end(), r.begin(), r.end());
    std::sort(all.begin(), all.end());
    addrs_.resize(all.size());
    vals_.resize(all.size());
    for (size_t i = 0; i < all.size(); ++i) addrs_[i] = all[i].first, vals_[i] = all[i].second;
    active_ = true;
    progress = 1;
    last_bytes = total;
    last_ms = (now_s() - t0) * 1000;
    return addrs_.size();
}

std::vector<double> ValueScanner::current(const std::vector<uint64_t>& addrs) {
    std::vector<double> out(addrs.size(), std::numeric_limits<double>::quiet_NaN());
    const int step = size();
    const size_t n = addrs.size();
    const int nw = n > 200'000 ? worker_count() : 1;
    std::atomic<uint64_t> bytes{0};
    parallel(nw, [&](int w) {
        const size_t lo = n * w / nw, hi = n * (w + 1) / nw;
        std::vector<uint8_t> buf;
        size_t i = lo;
        while (i < hi) {
            // блок до 64 КБ от страницы первого адреса: все кандидаты, что в него влезают
            const uint64_t bs = addrs[i] & ~0xFFFull, cap = bs + (64u << 10);
            size_t j = i + 1;
            while (j < hi && addrs[j] + step <= cap) ++j;
            const size_t len = size_t(addrs[j - 1] + step - bs);
            buf.resize(len);
            if (p_.read(bs, buf.data(), len)) {
                for (size_t k = i; k < j; ++k) out[k] = decode(buf.data() + (addrs[k] - bs));
            } else {   // в блоке есть недоступная страница — по одному
                uint8_t one[8];
                for (size_t k = i; k < j; ++k)
                    if (p_.read(addrs[k], one, step)) out[k] = decode(one);
            }
            bytes += len;
            i = j;
        }
    });
    last_bytes = bytes;
    return out;
}

size_t ValueScanner::next_scan(VMode mode, double target, double eps) {
    if (!active_ || addrs_.empty()) return 0;
    const double t0 = now_s();
    const std::vector<double> cur = current(addrs_);
    const bool is_int = type_ == VType::I32;
    const double itarget = std::round(target);
    size_t w = 0;
    for (size_t i = 0; i < addrs_.size(); ++i) {
        const double c = cur[i], p = vals_[i];
        if (!std::isfinite(c)) continue;
        bool keep = false;
        switch (mode) {
        case VMode::Exact: keep = is_int ? c == itarget : std::fabs(c - target) <= eps; break;
        case VMode::Increased: keep = c > p + eps; break;
        case VMode::Decreased: keep = c < p - eps; break;
        case VMode::Changed: keep = std::fabs(c - p) > eps; break;
        case VMode::Unchanged: keep = std::fabs(c - p) <= eps; break;
        }
        if (keep) {
            addrs_[w] = addrs_[i];
            vals_[w] = c;
            ++w;
        }
    }
    addrs_.resize(w);
    vals_.resize(w);
    last_ms = (now_s() - t0) * 1000;
    return w;
}

void ValueScanner::refresh() {
    if (!active_ || addrs_.empty()) return;
    vals_ = current(addrs_);
}

bool ValueScanner::write(uint64_t addr, double v) const {
    switch (type_) {
    case VType::F32: return p_.wr<float>(addr, float(v));
    case VType::I32: return p_.wr<int32_t>(addr, int32_t(std::lround(v)));
    default: return p_.wr<double>(addr, v);
    }
}
