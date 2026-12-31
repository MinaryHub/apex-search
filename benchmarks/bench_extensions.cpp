#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "apex/apex_search.hpp"
#include "apex/dynamic_apex.hpp"
#include "baselines.hpp"
#include "datasets.hpp"

#include <algorithm>
#include <atomic>
#include <barrier>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <pthread.h>
#include <sched.h>
#include <set>
#include <string>
#include <thread>
#include <vector>
#include <x86intrin.h>

using namespace apex;
using namespace apex_bench;
using Clock = std::chrono::steady_clock;

static inline uint64_t rdtscp_now() noexcept {
    unsigned aux = 0;
    return __rdtscp(&aux);
}

static void pin_current_thread(int cpu_id) {
    cpu_set_t set;
    CPU_ZERO(&set);
    CPU_SET(cpu_id, &set);
    (void)pthread_setaffinity_np(pthread_self(), sizeof(set), &set);
}

static double read_anon_hugepages_mb() {
#if defined(__linux__)
    std::ifstream ifs("/proc/self/smaps_rollup");
    std::string line;
    while (std::getline(ifs, line)) {
        if (line.rfind("AnonHugePages:", 0) == 0) {
            size_t kb = 0;
            std::sscanf(line.c_str() + 14, "%zu", &kb);
            return static_cast<double>(kb) / 1024.0;
        }
    }
#endif
    return 0.0;
}

// ============================================================================
// Order-Statistic Augmented B+Tree (LeafCap = 64, IntCap = 64)
// Supports exact rank lower_bound(key) -> size_t, insert(key), erase_one(key)
// ============================================================================
class DynamicBTree {
public:
    static constexpr uint16_t kLeafCap = 64;
    static constexpr uint16_t kIntCap  = 64;

    struct Node {
        bool is_leaf;
        uint16_t count;
        explicit Node(bool leaf) : is_leaf(leaf), count(0) {}
        virtual ~Node() = default;
    };

    struct LeafNode : Node {
        uint64_t keys[kLeafCap];
        LeafNode() : Node(true) {}
    };

    struct IntNode : Node {
        uint64_t max_keys[kIntCap];
        uint32_t child_sizes[kIntCap];
        Node*    children[kIntCap];
        IntNode() : Node(false) {}
    };

    DynamicBTree() = default;
    ~DynamicBTree() { clear(); }
    DynamicBTree(const DynamicBTree&) = delete;
    DynamicBTree& operator=(const DynamicBTree&) = delete;

    void clear() {
        free_node(root_);
        root_ = nullptr;
        total_size_ = 0;
        leaf_nodes_ = 0;
        int_nodes_ = 0;
    }

    void bulk_build_sorted(const uint64_t* a, size_t n) {
        clear();
        if (n == 0) return;
        total_size_ = n;

        // 75% fill factor (48 keys per leaf) for realistic dynamic B+Tree
        constexpr size_t kFill = 48;
        std::vector<Node*> level;
        std::vector<uint64_t> maxes;
        std::vector<uint32_t> sizes;
        level.reserve((n + kFill - 1) / kFill);
        maxes.reserve((n + kFill - 1) / kFill);
        sizes.reserve((n + kFill - 1) / kFill);

        for (size_t i = 0; i < n; i += kFill) {
            size_t cnt = std::min(kFill, n - i);
            auto* lf = new LeafNode();
            lf->count = static_cast<uint16_t>(cnt);
            std::memcpy(lf->keys, a + i, cnt * sizeof(uint64_t));
            level.push_back(lf);
            maxes.push_back(lf->keys[cnt - 1]);
            sizes.push_back(static_cast<uint32_t>(cnt));
            ++leaf_nodes_;
        }

        while (level.size() > 1) {
            std::vector<Node*> next_lvl;
            std::vector<uint64_t> next_max;
            std::vector<uint32_t> next_sz;
            for (size_t i = 0; i < level.size(); i += kFill) {
                size_t cnt = std::min(kFill, level.size() - i);
                auto* in = new IntNode();
                in->count = static_cast<uint16_t>(cnt);
                uint32_t sum = 0;
                for (size_t j = 0; j < cnt; ++j) {
                    in->children[j] = level[i + j];
                    in->max_keys[j] = maxes[i + j];
                    in->child_sizes[j] = sizes[i + j];
                    sum += sizes[i + j];
                }
                next_lvl.push_back(in);
                next_max.push_back(in->max_keys[cnt - 1]);
                next_sz.push_back(sum);
                ++int_nodes_;
            }
            level.swap(next_lvl);
            maxes.swap(next_max);
            sizes.swap(next_sz);
        }
        root_ = level[0];
    }

    [[nodiscard]] inline size_t lower_bound(uint64_t key) const noexcept {
        if (!root_) return 0;
        const Node* cur = root_;
        size_t rank = 0;
        while (!cur->is_leaf) {
            const auto* in = static_cast<const IntNode*>(cur);
            uint16_t i = 0;
            const uint16_t last = in->count - 1;
            while (i < last && in->max_keys[i] < key) {
                rank += in->child_sizes[i];
                ++i;
            }
            cur = in->children[i];
        }
        const auto* lf = static_cast<const LeafNode*>(cur);
        const uint64_t* base = lf->keys;
        size_t len = lf->count;
        while (len > 1) {
            size_t half = len >> 1;
            base = (base[half] < key) ? (base + half) : base;
            len -= half;
        }
        return rank + static_cast<size_t>(base - lf->keys) +
               static_cast<size_t>(lf->count > 0 && *base < key);
    }

    [[nodiscard]] inline bool contains(uint64_t key) const noexcept {
        if (!root_) return false;
        const Node* cur = root_;
        while (!cur->is_leaf) {
            const auto* in = static_cast<const IntNode*>(cur);
            uint16_t i = 0;
            const uint16_t last = in->count - 1;
            while (i < last && in->max_keys[i] < key) ++i;
            cur = in->children[i];
        }
        const auto* lf = static_cast<const LeafNode*>(cur);
        auto it = std::lower_bound(lf->keys, lf->keys + lf->count, key);
        return it != (lf->keys + lf->count) && *it == key;
    }

    void insert(uint64_t key) {
        if (!root_) {
            auto* lf = new LeafNode();
            lf->keys[0] = key;
            lf->count = 1;
            root_ = lf;
            total_size_ = 1;
            leaf_nodes_ = 1;
            return;
        }
        SplitRes sp = insert_rec(root_, key);
        ++total_size_;
        if (sp.new_node) {
            auto* nr = new IntNode();
            nr->count = 2;
            nr->children[0] = root_;
            nr->max_keys[0] = sp.left_max;
            nr->child_sizes[0] = sp.left_size;
            nr->children[1] = sp.new_node;
            nr->max_keys[1] = sp.right_max;
            nr->child_sizes[1] = sp.right_size;
            root_ = nr;
            ++int_nodes_;
        }
    }

    bool erase_one(uint64_t key) {
        if (!root_) return false;
        uint64_t new_max = 0;
        bool became_empty = false;
        if (!erase_rec(root_, key, new_max, became_empty)) return false;
        --total_size_;
        if (became_empty) {
            delete root_;
            if (root_->is_leaf) --leaf_nodes_;
            else --int_nodes_;
            root_ = nullptr;
            return true;
        }
        while (root_ && !root_->is_leaf && root_->count == 1) {
            auto* old = static_cast<IntNode*>(root_);
            root_ = old->children[0];
            delete old;
            --int_nodes_;
        }
        return true;
    }

    [[nodiscard]] size_t size() const noexcept { return total_size_; }
    [[nodiscard]] size_t memory_bytes() const noexcept {
        return sizeof(*this) + leaf_nodes_ * sizeof(LeafNode) + int_nodes_ * sizeof(IntNode);
    }

private:
    struct SplitRes {
        Node*    new_node   = nullptr;
        uint64_t left_max   = 0;
        uint32_t left_size  = 0;
        uint64_t right_max  = 0;
        uint32_t right_size = 0;
    };

    void free_node(Node* nd) {
        if (!nd) return;
        if (!nd->is_leaf) {
            auto* in = static_cast<IntNode*>(nd);
            for (uint16_t i = 0; i < in->count; ++i) free_node(in->children[i]);
        }
        delete nd;
    }

    SplitRes insert_rec(Node* nd, uint64_t key) {
        if (nd->is_leaf) {
            auto* lf = static_cast<LeafNode*>(nd);
            uint16_t pos = static_cast<uint16_t>(
                std::upper_bound(lf->keys, lf->keys + lf->count, key) - lf->keys);
            if (lf->count < kLeafCap) {
                if (pos < lf->count) {
                    std::memmove(lf->keys + pos + 1, lf->keys + pos, (lf->count - pos) * sizeof(uint64_t));
                }
                lf->keys[pos] = key;
                ++lf->count;
                return {nullptr, lf->keys[lf->count - 1], lf->count, 0, 0};
            }
            // Split full leaf into 32 + 33
            uint64_t tmp[kLeafCap + 1];
            std::memcpy(tmp, lf->keys, pos * sizeof(uint64_t));
            tmp[pos] = key;
            std::memcpy(tmp + pos + 1, lf->keys + pos, (kLeafCap - pos) * sizeof(uint64_t));

            constexpr uint16_t kMid = (kLeafCap + 1) / 2; // 32
            constexpr uint16_t kRight = (kLeafCap + 1) - kMid; // 33
            lf->count = kMid;
            std::memcpy(lf->keys, tmp, kMid * sizeof(uint64_t));

            auto* rf = new LeafNode();
            rf->count = kRight;
            std::memcpy(rf->keys, tmp + kMid, kRight * sizeof(uint64_t));
            ++leaf_nodes_;
            return {rf, lf->keys[kMid - 1], kMid, rf->keys[kRight - 1], kRight};
        }

        auto* in = static_cast<IntNode*>(nd);
        uint16_t idx = 0;
        const uint16_t last = in->count - 1;
        while (idx < last && in->max_keys[idx] < key) ++idx;

        SplitRes child_sp = insert_rec(in->children[idx], key);
        in->max_keys[idx] = child_sp.left_max;
        in->child_sizes[idx] = child_sp.left_size;

        if (!child_sp.new_node) {
            uint32_t sum = 0;
            for (uint16_t i = 0; i < in->count; ++i) sum += in->child_sizes[i];
            return {nullptr, in->max_keys[in->count - 1], sum, 0, 0};
        }

        // Insert new sibling at idx + 1
        uint16_t ins = idx + 1;
        if (in->count < kIntCap) {
            if (ins < in->count) {
                size_t move_n = in->count - ins;
                std::memmove(in->max_keys + ins + 1, in->max_keys + ins, move_n * sizeof(uint64_t));
                std::memmove(in->child_sizes + ins + 1, in->child_sizes + ins, move_n * sizeof(uint32_t));
                std::memmove(in->children + ins + 1, in->children + ins, move_n * sizeof(Node*));
            }
            in->max_keys[ins] = child_sp.right_max;
            in->child_sizes[ins] = child_sp.right_size;
            in->children[ins] = child_sp.new_node;
            ++in->count;
            uint32_t sum = 0;
            for (uint16_t i = 0; i < in->count; ++i) sum += in->child_sizes[i];
            return {nullptr, in->max_keys[in->count - 1], sum, 0, 0};
        }

        // Split full internal node into 32 + 33
        uint64_t t_max[kIntCap + 1];
        uint32_t t_sz[kIntCap + 1];
        Node*    t_ch[kIntCap + 1];
        std::memcpy(t_max, in->max_keys, ins * sizeof(uint64_t));
        std::memcpy(t_sz, in->child_sizes, ins * sizeof(uint32_t));
        std::memcpy(t_ch, in->children, ins * sizeof(Node*));
        t_max[ins] = child_sp.right_max;
        t_sz[ins] = child_sp.right_size;
        t_ch[ins] = child_sp.new_node;
        size_t tail = kIntCap - ins;
        std::memcpy(t_max + ins + 1, in->max_keys + ins, tail * sizeof(uint64_t));
        std::memcpy(t_sz + ins + 1, in->child_sizes + ins, tail * sizeof(uint32_t));
        std::memcpy(t_ch + ins + 1, in->children + ins, tail * sizeof(Node*));

        constexpr uint16_t kMid = (kIntCap + 1) / 2;
        constexpr uint16_t kRight = (kIntCap + 1) - kMid;
        in->count = kMid;
        std::memcpy(in->max_keys, t_max, kMid * sizeof(uint64_t));
        std::memcpy(in->child_sizes, t_sz, kMid * sizeof(uint32_t));
        std::memcpy(in->children, t_ch, kMid * sizeof(Node*));

        auto* rin = new IntNode();
        rin->count = kRight;
        std::memcpy(rin->max_keys, t_max + kMid, kRight * sizeof(uint64_t));
        std::memcpy(rin->child_sizes, t_sz + kMid, kRight * sizeof(uint32_t));
        std::memcpy(rin->children, t_ch + kMid, kRight * sizeof(Node*));
        ++int_nodes_;

        uint32_t lsum = 0, rsum = 0;
        for (uint16_t i = 0; i < kMid; ++i) lsum += in->child_sizes[i];
        for (uint16_t i = 0; i < kRight; ++i) rsum += rin->child_sizes[i];
        return {rin, in->max_keys[kMid - 1], lsum, rin->max_keys[kRight - 1], rsum};
    }

    bool erase_rec(Node* nd, uint64_t key, uint64_t& out_max, bool& out_empty) {
        if (nd->is_leaf) {
            auto* lf = static_cast<LeafNode*>(nd);
            uint16_t pos = static_cast<uint16_t>(
                std::lower_bound(lf->keys, lf->keys + lf->count, key) - lf->keys);
            if (pos >= lf->count || lf->keys[pos] != key) return false;
            if (pos + 1 < lf->count) {
                std::memmove(lf->keys + pos, lf->keys + pos + 1, (lf->count - pos - 1) * sizeof(uint64_t));
            }
            --lf->count;
            if (lf->count == 0) {
                out_empty = true;
            } else {
                out_empty = false;
                out_max = lf->keys[lf->count - 1];
            }
            return true;
        }

        auto* in = static_cast<IntNode*>(nd);
        uint16_t idx = 0;
        while (idx < in->count && in->max_keys[idx] < key) ++idx;
        if (idx >= in->count) return false;

        uint64_t c_max = 0;
        bool c_empty = false;
        if (!erase_rec(in->children[idx], key, c_max, c_empty)) return false;

        if (c_empty) {
            Node* dead = in->children[idx];
            bool was_leaf = dead->is_leaf;
            delete dead;
            if (was_leaf) --leaf_nodes_;
            else --int_nodes_;

            if (idx + 1 < in->count) {
                size_t mv = in->count - idx - 1;
                std::memmove(in->max_keys + idx, in->max_keys + idx + 1, mv * sizeof(uint64_t));
                std::memmove(in->child_sizes + idx, in->child_sizes + idx + 1, mv * sizeof(uint32_t));
                std::memmove(in->children + idx, in->children + idx + 1, mv * sizeof(Node*));
            }
            --in->count;
            if (in->count == 0) {
                out_empty = true;
                return true;
            }
        } else {
            in->max_keys[idx] = c_max;
            --in->child_sizes[idx];
        }
        out_empty = false;
        out_max = in->max_keys[in->count - 1];
        return true;
    }

    Node* root_ = nullptr;
    size_t total_size_ = 0;
    size_t leaf_nodes_ = 0;
    size_t int_nodes_ = 0;
};

// ============================================================================
// Experiment 1: 2 MiB HugePage (MADV_HUGEPAGE) vs 4 KB Page SOTA Comparison
// ============================================================================
struct ThpRecord {
    std::string scale;
    std::string dataset;
    std::string page_mode;
    std::string algo;
    std::string extra;
    double serial_ns;
    double serial_cyc;
    double stream_ns;
    double batch_ns;
    double batch_mops;
    double anon_huge_mb;
};

template <typename IndexT>
static ThpRecord measure_one_thp(
    const std::string& scale,
    const std::string& dist,
    const std::string& page_mode,
    const uint64_t* data, size_t n,
    const uint64_t* queries, size_t Q,
    const std::vector<size_t>& truth,
    std::vector<size_t>& batch_out,
    bool use_thp_internal,
    const std::string& name_override = "") {
    IndexT idx;
    if constexpr (std::is_same_v<IndexT, STreeAVX512>) {
        idx.build(data, n, use_thp_internal);
    } else {
        idx.build(data, n);
    }

    double huge_mb = read_anon_hugepages_mb();
    std::string name;
    std::string extra;
    if constexpr (std::is_same_v<IndexT, ApexIndex<uint64_t>>) {
        name = name_override.empty() ? "APEX-Search-v3" : name_override;
        char buf[96];
        std::snprintf(buf, sizeof(buf), "%s|S=%u|W=%u",
                      idx.router_mode_name(), idx.num_segments(), idx.window_size());
        extra = buf;
    } else {
        name = name_override.empty() ? std::string(idx.name()) : name_override;
    }

    // Verify 100% parity
    idx.lower_bound_batch(queries, Q, batch_out.data());
    for (size_t i = 0; i < Q; ++i) {
        if (batch_out[i] != truth[i]) {
            std::fprintf(stderr, "[FATAL] Exp1 verify mismatch %s/%s: i=%zu got=%zu exp=%zu\n",
                         name.c_str(), dist.c_str(), i, batch_out[i], truth[i]);
            std::abort();
        }
    }

    const size_t q_mask = Q - 1;
    volatile uint64_t sink = 0;
    {
        size_t acc = 0;
        for (size_t i = 0; i < std::min<size_t>(Q, 32768); ++i) acc ^= idx.lower_bound(queries[i]);
        sink ^= acc;
    }

    double best_ser = 1e18, best_cyc = 1e18, best_str = 1e18, best_bat = 1e18;
    for (int rep = 0; rep < 3; ++rep) {
        size_t prev = static_cast<size_t>(rep);
        uint64_t c0 = rdtscp_now();
        auto t0 = Clock::now();
        for (size_t i = 0; i < Q; ++i) {
            uint64_t q = queries[(i ^ (prev & q_mask)) & q_mask];
            prev = idx.lower_bound(q);
        }
        auto t1 = Clock::now();
        uint64_t c1 = rdtscp_now();
        sink ^= prev;
        double ns = std::chrono::duration<double, std::nano>(t1 - t0).count() / static_cast<double>(Q);
        double cyc = static_cast<double>(c1 - c0) / static_cast<double>(Q);
        if (ns < best_ser) { best_ser = ns; best_cyc = cyc; }
    }
    for (int rep = 0; rep < 3; ++rep) {
        size_t acc = 0;
        auto t0 = Clock::now();
        for (size_t i = 0; i < Q; ++i) acc ^= idx.lower_bound(queries[i]);
        auto t1 = Clock::now();
        sink ^= acc;
        double ns = std::chrono::duration<double, std::nano>(t1 - t0).count() / static_cast<double>(Q);
        if (ns < best_str) best_str = ns;
    }
    for (int rep = 0; rep < 3; ++rep) {
        auto t0 = Clock::now();
        idx.lower_bound_batch(queries, Q, batch_out.data());
        auto t1 = Clock::now();
        sink ^= batch_out[rep & 511];
        double ns = std::chrono::duration<double, std::nano>(t1 - t0).count() / static_cast<double>(Q);
        if (ns < best_bat) best_bat = ns;
    }

    ThpRecord rec{
        scale, dist, page_mode, name, extra,
        best_ser, best_cyc, best_str, best_bat, 1000.0 / best_bat, huge_mb
    };
    std::printf("  [%-5s] %-16s | Serial: %6.2f ns (%5.1f cyc) | Stream: %6.2f ns | Batch: %6.2f ns (%6.2f Mops/s) | THP=%5.1f MB %s\n",
                page_mode.c_str(), rec.algo.c_str(), rec.serial_ns, rec.serial_cyc,
                rec.stream_ns, rec.batch_ns, rec.batch_mops, rec.anon_huge_mb, rec.extra.c_str());
    std::fflush(stdout);
    return rec;
}

static void run_experiment_1_thp(std::vector<ThpRecord>& out) {
    pin_current_thread(0);
    std::printf("\n===============================================================================================================================\n");
    std::printf("EXPERIMENT 1: 2 MiB Transparent HugePage (MADV_HUGEPAGE) vs Standard 4 KB Page A/B Benchmark\n");
    std::printf("===============================================================================================================================\n");

    struct Case { std::string scale; DatasetKind kind; size_t n; size_t q; };
    const Case cases[] = {
        {"L3_10M",   DatasetKind::Uniform,               10'000'000, 1u << 18},
        {"L3_10M",   DatasetKind::LogNormal,             10'000'000, 1u << 18},
        {"L3_10M",   DatasetKind::Pareto,                10'000'000, 1u << 18},
        {"L3_10M",   DatasetKind::MultiTenant_Composite, 10'000'000, 1u << 18},
        {"DRAM_64M", DatasetKind::Uniform,               64'000'000, 1u << 18},
        {"DRAM_64M", DatasetKind::LogNormal,             64'000'000, 1u << 18},
        {"DRAM_64M", DatasetKind::Pareto,                64'000'000, 1u << 18},
        {"DRAM_64M", DatasetKind::MultiTenant_Composite, 64'000'000, 1u << 18},
    };

    for (const auto& c : cases) {
        const std::string dname = dataset_name(c.kind);
        std::printf("\n--- %s | %s (N=%zu, %.1f MB) ---\n",
                    c.scale.c_str(), dname.c_str(), c.n, (c.n * 8.0) / (1024.0 * 1024.0));

        auto vec_data = generate_dataset(c.kind, c.n, 0x517cc1b727220a95ULL + static_cast<uint64_t>(c.kind) * 31ULL);
        auto queries = generate_queries(vec_data, c.q, 0xfeedfacecafebeefULL + static_cast<uint64_t>(c.kind) * 17ULL);
        std::vector<size_t> truth(c.q);
        for (size_t i = 0; i < c.q; ++i) {
            truth[i] = static_cast<size_t>(std::lower_bound(vec_data.begin(), vec_data.end(), queries[i]) - vec_data.begin());
        }
        std::vector<size_t> batch_out(c.q);

        // Track A: Standard 4 KB Pages (std::vector)
        out.push_back(measure_one_thp<ApexIndex<uint64_t>>(c.scale, dname, "4KB", vec_data.data(), vec_data.size(), queries.data(), c.q, truth, batch_out, false));
        out.push_back(measure_one_thp<STreeAVX512>(c.scale, dname, "4KB", vec_data.data(), vec_data.size(), queries.data(), c.q, truth, batch_out, false));
        out.push_back(measure_one_thp<PGMIndex>(c.scale, dname, "4KB", vec_data.data(), vec_data.size(), queries.data(), c.q, truth, batch_out, false));
        out.push_back(measure_one_thp<RadixSplineIndex>(c.scale, dname, "4KB", vec_data.data(), vec_data.size(), queries.data(), c.q, truth, batch_out, false));
        out.push_back(measure_one_thp<StdLowerBound>(c.scale, dname, "4KB", vec_data.data(), vec_data.size(), queries.data(), c.q, truth, batch_out, false));

        // Track B: 2 MiB Transparent HugePages (MADV_HUGEPAGE)
        auto hp_data = HugePageBuffer<uint64_t>::from_vector(vec_data);
        auto hp_queries = HugePageBuffer<uint64_t>::from_vector(queries);
        vec_data.clear();
        vec_data.shrink_to_fit();

        out.push_back(measure_one_thp<ApexIndex<uint64_t>>(c.scale, dname, "2MB", hp_data.data(), hp_data.size(), hp_queries.data(), c.q, truth, batch_out, true));
        out.push_back(measure_one_thp<STreeAVX512>(c.scale, dname, "2MB", hp_data.data(), hp_data.size(), hp_queries.data(), c.q, truth, batch_out, true));
        out.push_back(measure_one_thp<PGMIndex>(c.scale, dname, "2MB", hp_data.data(), hp_data.size(), hp_queries.data(), c.q, truth, batch_out, true));
        out.push_back(measure_one_thp<RadixSplineIndex>(c.scale, dname, "2MB", hp_data.data(), hp_data.size(), hp_queries.data(), c.q, truth, batch_out, true));
        out.push_back(measure_one_thp<StdLowerBound>(c.scale, dname, "2MB", hp_data.data(), hp_data.size(), hp_queries.data(), c.q, truth, batch_out, true));
    }
}

// ============================================================================
// Experiment 2: Multi-Core Lock-Free Scalability (1 -> 2 -> 4 Physical Cores)
// ============================================================================
struct MultiCoreRecord {
    std::string scale;
    std::string dataset;
    std::string algo;
    int threads;
    double stream_mops;
    double batch_mops;
};

template <typename IndexT>
static void bench_multicore_algo(
    const std::string& scale,
    const std::string& dist,
    const HugePageBuffer<uint64_t>& data,
    const std::vector<HugePageBuffer<uint64_t>>& per_thread_queries,
    const std::string& algo_name,
    std::vector<MultiCoreRecord>& out) {
    IndexT idx;
    if constexpr (std::is_same_v<IndexT, STreeAVX512>) {
        idx.build(data.data(), data.size(), true);
    } else {
        idx.build(data.data(), data.size());
    }

    const size_t q_per_t = per_thread_queries[0].size();
    double base_stream = 0.0, base_batch = 0.0;

    for (int nt : {1, 2, 4}) {
        // Measure Stream QPS (synchronized via std::barrier)
        double best_stream_mops = 0.0;
        for (int rep = 0; rep < 2; ++rep) {
            std::barrier sync_start(nt);
            std::atomic<uint64_t> sink{0};
            std::vector<std::thread> workers;
            std::vector<double> elapsed_s(nt, 0.0);

            for (int t = 0; t < nt; ++t) {
                workers.emplace_back([&, t]() {
                    pin_current_thread(t);
                    const uint64_t* qs = per_thread_queries[t].data();
                    // Warmup
                    size_t w = 0;
                    for (size_t i = 0; i < 8192; ++i) w ^= idx.lower_bound(qs[i]);
                    sink.fetch_xor(w, std::memory_order_relaxed);

                    sync_start.arrive_and_wait();
                    auto t0 = Clock::now();
                    size_t acc = 0;
                    for (size_t i = 0; i < q_per_t; ++i) acc ^= idx.lower_bound(qs[i]);
                    auto t1 = Clock::now();
                    elapsed_s[t] = std::chrono::duration<double>(t1 - t0).count();
                    sink.fetch_xor(acc, std::memory_order_relaxed);
                });
            }
            for (auto& th : workers) th.join();
            double max_s = *std::max_element(elapsed_s.begin(), elapsed_s.end());
            double mops = (static_cast<double>(nt) * static_cast<double>(q_per_t)) / (max_s * 1e6);
            if (mops > best_stream_mops) best_stream_mops = mops;
        }

        // Measure MLP Batch QPS (synchronized via std::barrier)
        double best_batch_mops = 0.0;
        for (int rep = 0; rep < 2; ++rep) {
            std::barrier sync_start(nt);
            std::atomic<uint64_t> sink{0};
            std::vector<std::thread> workers;
            std::vector<double> elapsed_s(nt, 0.0);

            for (int t = 0; t < nt; ++t) {
                workers.emplace_back([&, t]() {
                    pin_current_thread(t);
                    const uint64_t* qs = per_thread_queries[t].data();
                    std::vector<size_t> local_out(q_per_t);
                    idx.lower_bound_batch(qs, 8192, local_out.data());

                    sync_start.arrive_and_wait();
                    auto t0 = Clock::now();
                    idx.lower_bound_batch(qs, q_per_t, local_out.data());
                    auto t1 = Clock::now();
                    elapsed_s[t] = std::chrono::duration<double>(t1 - t0).count();
                    sink.fetch_xor(local_out[0], std::memory_order_relaxed);
                });
            }
            for (auto& th : workers) th.join();
            double max_s = *std::max_element(elapsed_s.begin(), elapsed_s.end());
            double mops = (static_cast<double>(nt) * static_cast<double>(q_per_t)) / (max_s * 1e6);
            if (mops > best_batch_mops) best_batch_mops = mops;
        }

        if (nt == 1) { base_stream = best_stream_mops; base_batch = best_batch_mops; }
        std::printf("  %-16s | %dT | Stream: %7.2f Mops/s (%4.2fx) | Batch: %7.2f Mops/s (%4.2fx)\n",
                    algo_name.c_str(), nt,
                    best_stream_mops, best_stream_mops / base_stream,
                    best_batch_mops, best_batch_mops / base_batch);
        std::fflush(stdout);
        out.push_back(MultiCoreRecord{scale, dist, algo_name, nt, best_stream_mops, best_batch_mops});
    }
}

static void run_experiment_2_multicore(std::vector<MultiCoreRecord>& out) {
    std::printf("\n===============================================================================================================================\n");
    std::printf("EXPERIMENT 2: Multi-Core Lock-Free Shared-Index Scaling (1 -> 2 -> 4 Physical Cores, 2 MiB HugePages)\n");
    std::printf("===============================================================================================================================\n");

    struct Case { std::string scale; DatasetKind kind; size_t n; };
    const Case cases[] = {
        {"L3_10M",   DatasetKind::Uniform,               10'000'000},
        {"L3_10M",   DatasetKind::MultiTenant_Composite, 10'000'000},
        {"DRAM_64M", DatasetKind::Uniform,               64'000'000},
        {"DRAM_64M", DatasetKind::LogNormal,             64'000'000},
    };
    constexpr size_t Q_PER_THREAD = 1u << 19; // 524,288 queries per thread

    for (const auto& c : cases) {
        const std::string dname = dataset_name(c.kind);
        std::printf("\n--- %s | %s (N=%zu, Q/thread=%zu) ---\n",
                    c.scale.c_str(), dname.c_str(), c.n, Q_PER_THREAD);
        auto raw = generate_dataset(c.kind, c.n, 0x517cc1b727220a95ULL + static_cast<uint64_t>(c.kind) * 31ULL);
        auto hp_data = HugePageBuffer<uint64_t>::from_vector(raw);

        std::vector<HugePageBuffer<uint64_t>> thread_qs;
        thread_qs.reserve(4);
        for (int t = 0; t < 4; ++t) {
            auto qv = generate_queries(raw, Q_PER_THREAD, 0xabc00000ULL + static_cast<uint64_t>(t) * 997ULL);
            thread_qs.push_back(HugePageBuffer<uint64_t>::from_vector(qv));
        }
        raw.clear();
        raw.shrink_to_fit();

        bench_multicore_algo<ApexIndex<uint64_t>>(c.scale, dname, hp_data, thread_qs, "APEX-Search-v3", out);
        bench_multicore_algo<STreeAVX512>(c.scale, dname, hp_data, thread_qs, "STreeAVX512", out);
        bench_multicore_algo<PGMIndex>(c.scale, dname, hp_data, thread_qs, "PGMIndex", out);
        bench_multicore_algo<StdLowerBound>(c.scale, dname, hp_data, thread_qs, "std::lower_bound", out);
    }
}

// ============================================================================
// Experiment 3: Dynamic Mutable Index Benchmark
// DynamicApexIndex vs Order-Statistic DynamicBTree<64> vs std::multiset
// ============================================================================
struct DynamicRecord {
    std::string dataset;
    std::string algo;
    double build_ms;
    double mem_mb;
    double mutate_ns;
    double mutate_mops;
    double htap_ns;
    double htap_mops;
    double read_uncomp_ns;
    double read_comp_ns;
    double batch_uncomp_mops;
    double batch_comp_mops;
    double compact_ms;
};

static void run_experiment_3_dynamic(std::vector<DynamicRecord>& out) {
    pin_current_thread(0);
    std::printf("\n===============================================================================================================================\n");
    std::printf("EXPERIMENT 3: Dynamic Mutable Index (DynamicApexIndex vs Order-Statistic DynamicBTree<64> vs std::multiset)\n");
    std::printf("===============================================================================================================================\n");

    constexpr size_t N_INIT = 2'000'000;
    constexpr size_t N_MUT  = 500'000;   // 70% insert + 30% erase_one
    constexpr size_t N_HTAP = 1'000'000; // 90% rank lower_bound + 5% insert + 5% erase_one
    constexpr size_t N_READ = 262'144;

    const DatasetKind dists[] = {DatasetKind::Uniform, DatasetKind::LogNormal};
    for (DatasetKind kind : dists) {
        const std::string dname = dataset_name(kind);
        std::printf("\n--- Dynamic Workload: %s (Preload N=%zu, Mut=%zu, HTAP=%zu) ---\n",
                    dname.c_str(), N_INIT, N_MUT, N_HTAP);

        auto init = generate_dataset(kind, N_INIT, 0x3333444455556666ULL + static_cast<uint64_t>(kind));
        Xoshiro256SS rng(0x7777888899990000ULL + static_cast<uint64_t>(kind));

        // Pre-generate identical mutation & HTAP operation streams for all 3 structures
        struct Op { uint8_t type; uint64_t key; }; // 0=read, 1=insert, 2=erase
        std::vector<Op> mut_ops(N_MUT);
        for (size_t i = 0; i < N_MUT; ++i) {
            if ((rng.next() % 100u) < 70u) {
                uint64_t base = init[rng.next() % N_INIT];
                mut_ops[i] = {1, base + (rng.next() & 1023ULL)};
            } else {
                mut_ops[i] = {2, init[rng.next() % N_INIT]};
            }
        }
        std::vector<Op> htap_ops(N_HTAP);
        for (size_t i = 0; i < N_HTAP; ++i) {
            uint32_t r = static_cast<uint32_t>(rng.next() % 100u);
            if (r < 90u) {
                uint64_t base = init[rng.next() % N_INIT];
                htap_ops[i] = {0, base + (rng.next() & 15ULL)};
            } else if (r < 95u) {
                uint64_t base = init[rng.next() % N_INIT];
                htap_ops[i] = {1, base + (rng.next() & 1023ULL)};
            } else {
                htap_ops[i] = {2, init[rng.next() % N_INIT]};
            }
        }
        auto read_qs = generate_queries(init, N_READ, 0x1234567890abcdefULL);
        std::vector<size_t> apex_uncomp_res(N_READ), apex_comp_res(N_READ), btree_res(N_READ);

        // 1. DynamicApexIndex
        {
            auto t0 = Clock::now();
            DynamicApexIndex<uint64_t, 4096> dyn(init.data(), init.size());
            auto t1 = Clock::now();
            double build_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();

            auto tm0 = Clock::now();
            size_t erased_cnt = 0;
            for (const auto& op : mut_ops) {
                if (op.type == 1) dyn.insert(op.key);
                else erased_cnt += dyn.erase_one(op.key);
            }
            auto tm1 = Clock::now();
            double mut_ns = std::chrono::duration<double, std::nano>(tm1 - tm0).count() / static_cast<double>(N_MUT);

            auto th0 = Clock::now();
            size_t htap_acc = 0;
            for (const auto& op : htap_ops) {
                if (op.type == 0) htap_acc ^= dyn.lower_bound(op.key);
                else if (op.type == 1) dyn.insert(op.key);
                else htap_acc ^= dyn.erase_one(op.key);
            }
            auto th1 = Clock::now();
            double htap_ns = std::chrono::duration<double, std::nano>(th1 - th0).count() / static_cast<double>(N_HTAP);

            double mem_mb = static_cast<double>(dyn.memory_bytes()) / (1024.0 * 1024.0);

            // Uncompacted single & batch rank read
            auto tr0 = Clock::now();
            size_t r_acc = 0;
            for (size_t i = 0; i < N_READ; ++i) r_acc ^= dyn.lower_bound(read_qs[i]);
            auto tr1 = Clock::now();
            double read_uncomp_ns = std::chrono::duration<double, std::nano>(tr1 - tr0).count() / static_cast<double>(N_READ);

            auto tb0 = Clock::now();
            dyn.lower_bound_batch(read_qs.data(), N_READ, apex_uncomp_res.data());
            auto tb1 = Clock::now();
            double bat_uncomp_mops = static_cast<double>(N_READ) / (std::chrono::duration<double>(tb1 - tb0).count() * 1e6);

            // Explicit compact()
            auto tc0 = Clock::now();
            dyn.compact();
            auto tc1 = Clock::now();
            double compact_ms = std::chrono::duration<double, std::milli>(tc1 - tc0).count();

            // Post-compact single & batch rank read
            auto trc0 = Clock::now();
            for (size_t i = 0; i < N_READ; ++i) r_acc ^= dyn.lower_bound(read_qs[i]);
            auto trc1 = Clock::now();
            double read_comp_ns = std::chrono::duration<double, std::nano>(trc1 - trc0).count() / static_cast<double>(N_READ);

            auto tbc0 = Clock::now();
            dyn.lower_bound_batch(read_qs.data(), N_READ, apex_comp_res.data());
            auto tbc1 = Clock::now();
            double bat_comp_mops = static_cast<double>(N_READ) / (std::chrono::duration<double>(tbc1 - tbc0).count() * 1e6);

            volatile size_t sink = erased_cnt ^ htap_acc ^ r_acc;
            (void)sink;

            for (size_t i = 0; i < N_READ; ++i) assert(apex_uncomp_res[i] == apex_comp_res[i]);

            auto st = dyn.stats();
            std::printf("  %-18s | Build: %6.1f ms | Mem: %6.1f MB | Mut: %6.1f ns (%5.2f Mops/s) | HTAP: %6.1f ns (%5.2f Mops/s) | Read(U/C): %5.1f/%5.1f ns | Batch(U/C): %5.2f/%5.2f Mops/s | Compact: %.1f ms (live=%zu)\n",
                        "DynamicApexIndex", build_ms, mem_mb, mut_ns, 1000.0 / mut_ns,
                        htap_ns, 1000.0 / htap_ns, read_uncomp_ns, read_comp_ns,
                        bat_uncomp_mops, bat_comp_mops, compact_ms, st.live_size);
            out.push_back(DynamicRecord{
                dname, "DynamicApexIndex", build_ms, mem_mb, mut_ns, 1000.0 / mut_ns,
                htap_ns, 1000.0 / htap_ns, read_uncomp_ns, read_comp_ns,
                bat_uncomp_mops, bat_comp_mops, compact_ms
            });
        }

        // 2. Order-Statistic DynamicBTree<64>
        {
            DynamicBTree bt;
            auto t0 = Clock::now();
            bt.bulk_build_sorted(init.data(), init.size());
            auto t1 = Clock::now();
            double build_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();

            auto tm0 = Clock::now();
            size_t erased_cnt = 0;
            for (const auto& op : mut_ops) {
                if (op.type == 1) bt.insert(op.key);
                else erased_cnt += bt.erase_one(op.key);
            }
            auto tm1 = Clock::now();
            double mut_ns = std::chrono::duration<double, std::nano>(tm1 - tm0).count() / static_cast<double>(N_MUT);

            auto th0 = Clock::now();
            size_t htap_acc = 0;
            for (const auto& op : htap_ops) {
                if (op.type == 0) htap_acc ^= bt.lower_bound(op.key);
                else if (op.type == 1) bt.insert(op.key);
                else htap_acc ^= bt.erase_one(op.key);
            }
            auto th1 = Clock::now();
            double htap_ns = std::chrono::duration<double, std::nano>(th1 - th0).count() / static_cast<double>(N_HTAP);

            double mem_mb = static_cast<double>(bt.memory_bytes()) / (1024.0 * 1024.0);

            auto tr0 = Clock::now();
            for (size_t i = 0; i < N_READ; ++i) btree_res[i] = bt.lower_bound(read_qs[i]);
            auto tr1 = Clock::now();
            double read_ns = std::chrono::duration<double, std::nano>(tr1 - tr0).count() / static_cast<double>(N_READ);
            double bat_mops = 1000.0 / read_ns;

            volatile size_t sink = erased_cnt ^ htap_acc;
            (void)sink;

            // Cross-verify 100% exact dynamic rank parity between DynamicApexIndex and DynamicBTree!
            for (size_t i = 0; i < N_READ; ++i) {
                if (btree_res[i] != apex_comp_res[i]) {
                    std::fprintf(stderr, "[FATAL] Dynamic parity mismatch at i=%zu: apex=%zu btree=%zu\n",
                                 i, apex_comp_res[i], btree_res[i]);
                    std::abort();
                }
            }

            std::printf("  %-18s | Build: %6.1f ms | Mem: %6.1f MB | Mut: %6.1f ns (%5.2f Mops/s) | HTAP: %6.1f ns (%5.2f Mops/s) | Read: %5.1f ns | Batch: %5.2f Mops/s (live=%zu, 100%% parity OK)\n",
                        "DynamicBTree<64>", build_ms, mem_mb, mut_ns, 1000.0 / mut_ns,
                        htap_ns, 1000.0 / htap_ns, read_ns, bat_mops, bt.size());
            out.push_back(DynamicRecord{
                dname, "DynamicBTree<64>", build_ms, mem_mb, mut_ns, 1000.0 / mut_ns,
                htap_ns, 1000.0 / htap_ns, read_ns, read_ns, bat_mops, bat_mops, 0.0
            });
        }

        // 3. std::multiset<uint64_t> (Red-Black Tree; iterator lower_bound without O(1) rank)
        {
            auto t0 = Clock::now();
            std::multiset<uint64_t> ms(init.begin(), init.end());
            auto t1 = Clock::now();
            double build_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();

            auto tm0 = Clock::now();
            size_t erased_cnt = 0;
            for (const auto& op : mut_ops) {
                if (op.type == 1) ms.insert(op.key);
                else {
                    auto it = ms.find(op.key);
                    if (it != ms.end()) { ms.erase(it); ++erased_cnt; }
                }
            }
            auto tm1 = Clock::now();
            double mut_ns = std::chrono::duration<double, std::nano>(tm1 - tm0).count() / static_cast<double>(N_MUT);

            auto th0 = Clock::now();
            size_t htap_acc = 0;
            for (const auto& op : htap_ops) {
                if (op.type == 0) {
                    auto it = ms.lower_bound(op.key);
                    htap_acc ^= (it != ms.end()) ? *it : 0ULL;
                } else if (op.type == 1) {
                    ms.insert(op.key);
                } else {
                    auto it = ms.find(op.key);
                    if (it != ms.end()) { ms.erase(it); htap_acc ^= 1; }
                }
            }
            auto th1 = Clock::now();
            double htap_ns = std::chrono::duration<double, std::nano>(th1 - th0).count() / static_cast<double>(N_HTAP);

            // RB-tree node in libstdc++ is 40 bytes (color + 3 pointers + key) -> 48B allocator chunk
            double mem_mb = (static_cast<double>(ms.size()) * 48.0) / (1024.0 * 1024.0);

            auto tr0 = Clock::now();
            size_t r_acc = 0;
            for (size_t i = 0; i < N_READ; ++i) {
                auto it = ms.lower_bound(read_qs[i]);
                r_acc ^= (it != ms.end()) ? *it : 0ULL;
            }
            auto tr1 = Clock::now();
            double read_ns = std::chrono::duration<double, std::nano>(tr1 - tr0).count() / static_cast<double>(N_READ);
            double bat_mops = 1000.0 / read_ns;

            volatile size_t sink = erased_cnt ^ htap_acc ^ r_acc;
            (void)sink;

            std::printf("  %-18s | Build: %6.1f ms | Mem: %6.1f MB | Mut: %6.1f ns (%5.2f Mops/s) | HTAP: %6.1f ns (%5.2f Mops/s) | Read(iter): %5.1f ns | Batch: %5.2f Mops/s (live=%zu)\n",
                        "std::multiset", build_ms, mem_mb, mut_ns, 1000.0 / mut_ns,
                        htap_ns, 1000.0 / htap_ns, read_ns, bat_mops, ms.size());
            out.push_back(DynamicRecord{
                dname, "std::multiset", build_ms, mem_mb, mut_ns, 1000.0 / mut_ns,
                htap_ns, 1000.0 / htap_ns, read_ns, read_ns, bat_mops, bat_mops, 0.0
            });
        }
    }
}

static void write_extensions_json(
    const std::string& path,
    const std::vector<ThpRecord>& thp,
    const std::vector<MultiCoreRecord>& mc,
    const std::vector<DynamicRecord>& dyn) {
    std::ofstream ofs(path);
    ofs << std::fixed << std::setprecision(3);
    ofs << "{\n  \"hugepage_ab\": [\n";
    for (size_t i = 0; i < thp.size(); ++i) {
        const auto& r = thp[i];
        ofs << "    {\"scale\":\"" << r.scale << "\",\"dataset\":\"" << r.dataset
            << "\",\"page_mode\":\"" << r.page_mode << "\",\"algo\":\"" << r.algo
            << "\",\"extra\":\"" << r.extra << "\",\"serial_ns\":" << r.serial_ns
            << ",\"serial_cyc\":" << r.serial_cyc << ",\"stream_ns\":" << r.stream_ns
            << ",\"batch_ns\":" << r.batch_ns << ",\"batch_mops\":" << r.batch_mops
            << ",\"anon_huge_mb\":" << r.anon_huge_mb << "}"
            << (i + 1 < thp.size() ? "," : "") << "\n";
    }
    ofs << "  ],\n  \"multicore_scaling\": [\n";
    for (size_t i = 0; i < mc.size(); ++i) {
        const auto& r = mc[i];
        ofs << "    {\"scale\":\"" << r.scale << "\",\"dataset\":\"" << r.dataset
            << "\",\"algo\":\"" << r.algo << "\",\"threads\":" << r.threads
            << ",\"stream_mops\":" << r.stream_mops << ",\"batch_mops\":" << r.batch_mops << "}"
            << (i + 1 < mc.size() ? "," : "") << "\n";
    }
    ofs << "  ],\n  \"dynamic_index\": [\n";
    for (size_t i = 0; i < dyn.size(); ++i) {
        const auto& r = dyn[i];
        ofs << "    {\"dataset\":\"" << r.dataset << "\",\"algo\":\"" << r.algo
            << "\",\"build_ms\":" << r.build_ms << ",\"mem_mb\":" << r.mem_mb
            << ",\"mutate_ns\":" << r.mutate_ns << ",\"mutate_mops\":" << r.mutate_mops
            << ",\"htap_ns\":" << r.htap_ns << ",\"htap_mops\":" << r.htap_mops
            << ",\"read_uncomp_ns\":" << r.read_uncomp_ns << ",\"read_comp_ns\":" << r.read_comp_ns
            << ",\"batch_uncomp_mops\":" << r.batch_uncomp_mops
            << ",\"batch_comp_mops\":" << r.batch_comp_mops
            << ",\"compact_ms\":" << r.compact_ms << "}"
            << (i + 1 < dyn.size() ? "," : "") << "\n";
    }
    ofs << "  ]\n}\n";
}

int main() {
    std::vector<ThpRecord> thp;
    std::vector<MultiCoreRecord> mc;
    std::vector<DynamicRecord> dyn;

    run_experiment_1_thp(thp);
    run_experiment_2_multicore(mc);
    run_experiment_3_dynamic(dyn);

    write_extensions_json("results/benchmark_extensions.json", thp, mc, dyn);
    std::printf("\n[DONE] Saved extension benchmarks to results/benchmark_extensions.json\n");
    return 0;
}
