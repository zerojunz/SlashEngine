#pragma once

#include "slash/core/jobs.hpp"
#include "slash/core/result.hpp"

#include <span>
#include <vector>

namespace slash {

[[nodiscard]] double ordered_sum(std::span<const double> values);
[[nodiscard]] double ordered_dot(std::span<const double> a, std::span<const double> b);

struct DenseMatrix {
    int rows = 0;
    int cols = 0;
    std::vector<double> values;

    [[nodiscard]] double& at(int r, int c);
    [[nodiscard]] double at(int r, int c) const;
};

[[nodiscard]] Result<std::vector<double>> solve_spd(DenseMatrix a, std::span<const double> b);

[[nodiscard]] Result<std::vector<double>>
least_squares(const DenseMatrix& a, std::span<const double> b, double ridge = 0.0);

struct SymmetricEigen {
    std::vector<double> values;
    DenseMatrix vectors;
};

[[nodiscard]] SymmetricEigen symmetric_eigen(DenseMatrix a, int sweeps = 64);

struct SparseMatrix {
    int size = 0;
    std::vector<int> row_start;
    std::vector<int> columns;
    std::vector<double> values;
};

void conjugate_gradient(const SparseMatrix& a, std::span<const double> b, std::span<double> x,
                        int iterations, jobs::Pool* pool = nullptr);

}
