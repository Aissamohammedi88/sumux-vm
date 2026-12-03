// ==============================================================================
// NEXUS TENSOR GRAPH ENGINE v2.0 (SILICIUM ISO C++23)
// Auteur : Aissa Mohammedi
// ==============================================================================
#include <iostream>
#include <vector>
#include <memory>
#include <unordered_map>
#include <functional>
#include <cmath>
#include <span>
#include <chrono>
#include <concepts>
#include <mutex>
#include <cstddef>

namespace Nexus::Core {
template <typename T> concept FloatingPoint = std::floating_point<T>;
constexpr size_t SILICON_ALIGN = 64;

class alignas(SILICON_ALIGN) MemoryPool {
private:
    std::byte* buf_ = nullptr;
    size_t cap_ = 0;
    size_t off_ = 0;
    mutable std::mutex mtx_;
public:
    explicit MemoryPool(size_t cap = 64 * 1024 * 1024) : cap_(cap), off_(0) {
        buf_ = static_cast<std::byte*>(::operator new[](cap_, std::align_val_t{SILICON_ALIGN}));
    }
    ~MemoryPool() { if (buf_) ::operator delete[](buf_, std::align_val_t{SILICON_ALIGN}); }
    std::byte* allocate(size_t sz) {
        std::lock_guard<std::mutex> lock(mtx_);
        size_t aligned = (sz + SILICON_ALIGN - 1) & ~(SILICON_ALIGN - 1);
        std::byte* p = buf_ + off_;
        off_ += aligned;
        return p;
    }
};

inline MemoryPool GlobalPool{64 * 1024 * 1024};

template <FloatingPoint T>
class Tensor {
private:
    T* data_ = nullptr;
    std::vector<size_t> shape_;
    size_t total_ = 0;
public:
    explicit Tensor(const std::vector<size_t>& shape, MemoryPool& pool = GlobalPool) : shape_(shape) {
        total_ = 1; for (auto s : shape) total_ *= s;
        data_ = reinterpret_cast<T*>(pool.allocate(total_ * sizeof(T)));
        std::fill_n(data_, total_, T{0});
    }
    T* data() noexcept { return data_; }
    const T* data() const noexcept { return data_; }
    size_t size() const noexcept { return total_; }
    const std::vector<size_t>& shape() const noexcept { return shape_; }
    std::span<T> as_span() noexcept { return std::span<T>(data_, total_); }
    T& operator[](size_t idx) { return data_[idx]; }
    const T& operator[](size_t idx) const { return data_[idx]; }
};

template <FloatingPoint T> struct Node;
template <FloatingPoint T> using NodePtr = std::shared_ptr<Node<T>>;
template <FloatingPoint T>
struct Node {
    std::string name;
    Tensor<T> value;
    std::vector<NodePtr<T>> inputs;
    std::function<void(Node<T>&)> kernel;
    explicit Node(std::string n, const std::vector<size_t>& sh) : name(std::move(n)), value(sh) {}
};

template <FloatingPoint T>
struct Kernels {
    static void add(Node<T>& n) noexcept {
        auto out = n.value.as_span(), in1 = n.inputs[0]->value.as_span(), in2 = n.inputs[1]->value.as_span();
        #pragma GCC ivdep
        for (size_t i = 0; i < out.size(); ++i) out[i] = in1[i] + in2[i];
    }
    static void relu(Node<T>& n) noexcept {
        auto out = n.value.as_span(), in = n.inputs[0]->value.as_span();
        #pragma GCC ivdep
        for (size_t i = 0; i < out.size(); ++i) out[i] = (in[i] > T{0}) ? in[i] : T{0};
    }
    static void matmul(Node<T>& n) noexcept {
        const auto& A = n.inputs[0]->value;
        const auto& B = n.inputs[1]->value;
        auto& C = n.value;
        size_t M = A.shape()[0], K = A.shape()[1], N = B.shape()[1];
        const T* a = A.data(); const T* b = B.data(); T* c = C.data();
        std::fill_n(c, M * N, T{0});
        for (size_t i = 0; i < M; ++i) {
            for (size_t k = 0; k < K; ++k) {
                const T a_ik = a[i * K + k];
                #pragma GCC ivdep
                for (size_t j = 0; j < N; ++j) c[i * N + j] += a_ik * b[k * N + j];
            }
        }
    }
};

template <FloatingPoint T>
class Engine {
private:
    std::vector<NodePtr<T>> plan_;
public:
    NodePtr<T> input(std::string n, std::vector<size_t> sh) { return std::make_shared<Node<T>>(n, sh); }
    NodePtr<T> add(NodePtr<T> a, NodePtr<T> b) {
        auto n = std::make_shared<Node<T>>("Add", a->value.shape());
        n->inputs = {a, b}; n->kernel = Kernels<T>::add; return n;
    }
    NodePtr<T> relu(NodePtr<T> a) {
        auto n = std::make_shared<Node<T>>("ReLU", a->value.shape());
        n->inputs = {a}; n->kernel = Kernels<T>::relu; return n;
    }
    NodePtr<T> matmul(NodePtr<T> a, NodePtr<T> b) {
        auto n = std::make_shared<Node<T>>("MatMul", std::vector<size_t>{a->value.shape()[0], b->value.shape()[1]});
        n->inputs = {a, b}; n->kernel = Kernels<T>::matmul; return n;
    }
    void set_plan(std::vector<NodePtr<T>> p) { plan_ = std::move(p); }
    void forward() { for (auto& n : plan_) if (n->kernel) n->kernel(*n); }
};
}

int main() {
    using namespace Nexus::Core;
    Engine<float> engine;
    auto X = engine.input("X", {4, 8});
    auto W = engine.input("W", {8, 4});
    auto B = engine.input("B", {4, 4});
    for (size_t i = 0; i < X->value.size(); ++i) X->value[i] = 1.0f;
    for (size_t i = 0; i < W->value.size(); ++i) W->value[i] = 0.5f;
    for (size_t i = 0; i < B->value.size(); ++i) B->value[i] = 0.1f;
    auto XW = engine.matmul(X, W);
    auto Affine = engine.add(XW, B);
    auto Out = engine.relu(Affine);
    engine.set_plan({XW, Affine, Out});

    auto t0 = std::chrono::high_resolution_clock::now();
    for (int i = 0; i < 100000; ++i) engine.forward();
    auto t1 = std::chrono::high_resolution_clock::now();
    auto us = std::chrono::duration_cast<std::chrono::microseconds>(t1 - t0).count();

    std::cout << "[OK] NEXUS TENSOR GRAPH ENGINE v2.0 - Silicium C++23\n";
    std::cout << "     Output[0,0] = " << Out->value[0] << " (Attendu: 4.1)\n";
    std::cout << "     100k passes en " << us << " us (" << (double)us / 100.0 << " ns/pass)\n";
    return 0;
}
