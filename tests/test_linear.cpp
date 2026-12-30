#include "slash/core/jobs.hpp"
#include "slash/core/linear.hpp"
#include "slash/core/sha256.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <cstddef>
#include <cstring>
#include <string>
#include <vector>

namespace slash {
namespace {

std::string hash_doubles(std::span<const double> values) {
    std::string bytes(values.size() * sizeof(double), '\0');
    if (!bytes.empty()) {
        std::memcpy(bytes.data(), values.data(), bytes.size());
    }
    return sha256_hex(bytes);
}

SparseMatrix laplacian_1d(int n) {
    SparseMatrix a;
    a.size = n;
    a.row_start.resize(static_cast<std::size_t>(n) + 1, 0);
    for (int i = 0; i < n; ++i) {
        a.row_start[static_cast<std::size_t>(i)] = static_cast<int>(a.columns.size());
        if (i > 0) {
            a.columns.push_back(i - 1);
            a.values.push_back(-1.0);
        }
        a.columns.push_back(i);
        a.values.push_back(2.0);
        if (i + 1 < n) {
            a.columns.push_back(i + 1);
            a.values.push_back(-1.0);
        }
    }
    a.row_start[static_cast<std::size_t>(n)] = static_cast<int>(a.columns.size());
    return a;
}

}

TEST_CASE("linear: solve_spd solves a known 3x3") {
    DenseMatrix a;
    a.rows = 3;
    a.cols = 3;
    a.values = {4.0, 1.0, 0.0, 1.0, 3.0, 1.0, 0.0, 1.0, 2.0};
    const std::vector<double> truth = {1.0, -2.0, 3.0};
    std::vector<double> b(3, 0.0);
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) {
            b[static_cast<std::size_t>(i)] += a.at(i, j) * truth[static_cast<std::size_t>(j)];
        }
    }
    const auto solved = solve_spd(a, b);
    REQUIRE(solved.ok());
    REQUIRE(solved.value().size() == 3);
    for (std::size_t i = 0; i < 3; ++i) {
        CHECK(std::abs(solved.value()[i] - truth[i]) < 1e-12);
    }
}

TEST_CASE("linear: solve_spd refuses a matrix that isn't positive definite") {
    DenseMatrix a;
    a.rows = 2;
    a.cols = 2;
    a.values = {1.0, 2.0, 2.0, 1.0};
    const std::vector<double> b = {1.0, 1.0};
    const auto solved = solve_spd(a, b);
    CHECK(!solved.ok());
    CHECK(solved.error().message.find("not positive definite at row 1") != std::string::npos);
}

TEST_CASE("linear: symmetric_eigen recovers planted values and vectors") {
    DenseMatrix q;
    q.rows = 4;
    q.cols = 4;
    q.values = {0.5, 0.5, 0.5,  0.5,  0.5, -0.5, 0.5,  -0.5,
                0.5, 0.5, -0.5, -0.5, 0.5, -0.5, -0.5, 0.5};
    const std::vector<double> diag = {5.0, 2.0, 2.0, 0.5};
    DenseMatrix a;
    a.rows = 4;
    a.cols = 4;
    a.values.assign(16, 0.0);
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) {
            double s = 0.0;
            for (int k = 0; k < 4; ++k) {
                s += q.at(i, k) * diag[static_cast<std::size_t>(k)] * q.at(j, k);
            }
            a.at(i, j) = s;
        }
    }
    const SymmetricEigen eig = symmetric_eigen(a, 64);
    REQUIRE(eig.values.size() == 4);
    for (std::size_t i = 0; i < 4; ++i) {
        CHECK(std::abs(eig.values[i] - diag[i]) < 1e-12);
    }
    for (int k = 0; k < 4; ++k) {
        for (int i = 0; i < 4; ++i) {
            double av = 0.0;
            for (int j = 0; j < 4; ++j) {
                av += a.at(i, j) * eig.vectors.at(j, k);
            }
            CHECK(std::abs(av - (eig.values[static_cast<std::size_t>(k)] * eig.vectors.at(i, k))) <
                  1e-10);
        }
    }
}

TEST_CASE("linear: conjugate_gradient solves a 1D Laplacian with a known answer") {
    constexpr int kN = 1000;
    const SparseMatrix a = laplacian_1d(kN);
    std::vector<double> truth(static_cast<std::size_t>(kN));
    for (int i = 0; i < kN; ++i) {
        truth[static_cast<std::size_t>(i)] = static_cast<double>((i % 7) - 3);
    }
    std::vector<double> b(static_cast<std::size_t>(kN), 0.0);
    for (int i = 0; i < kN; ++i) {
        for (int idx = a.row_start[static_cast<std::size_t>(i)];
             idx < a.row_start[static_cast<std::size_t>(i) + 1]; ++idx) {
            b[static_cast<std::size_t>(i)] +=
                a.values[static_cast<std::size_t>(idx)] *
                truth[static_cast<std::size_t>(a.columns[static_cast<std::size_t>(idx)])];
        }
    }
    std::vector<double> x(static_cast<std::size_t>(kN), 0.0);
    conjugate_gradient(a, b, x, kN, nullptr);

    double max_res = 0.0;
    for (int i = 0; i < kN; ++i) {
        double ax = 0.0;
        for (int idx = a.row_start[static_cast<std::size_t>(i)];
             idx < a.row_start[static_cast<std::size_t>(i) + 1]; ++idx) {
            ax += a.values[static_cast<std::size_t>(idx)] *
                  x[static_cast<std::size_t>(a.columns[static_cast<std::size_t>(idx)])];
        }
        max_res = std::max(max_res, std::abs(ax - b[static_cast<std::size_t>(i)]));
    }
    CHECK(max_res < 1e-8);
}

TEST_CASE("linear: results are the same bytes with no worker threads and with four") {
    constexpr int kN = 1000;
    const SparseMatrix a = laplacian_1d(kN);
    std::vector<double> b(static_cast<std::size_t>(kN));
    for (int i = 0; i < kN; ++i) {
        b[static_cast<std::size_t>(i)] = static_cast<double>(((i * 13) % 11) - 5);
    }
    std::vector<double> x0(static_cast<std::size_t>(kN), 0.0);
    std::vector<double> x4(static_cast<std::size_t>(kN), 0.0);
    {
        jobs::Pool pool(0);
        conjugate_gradient(a, b, x0, 200, &pool);
    }
    {
        jobs::Pool pool(4);
        conjugate_gradient(a, b, x4, 200, &pool);
    }
    CHECK(hash_doubles(x0) == hash_doubles(x4));
}

}
