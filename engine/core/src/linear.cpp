#include "slash/core/linear.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <functional>
#include <numeric>
#include <string>
#include <utility>
#include <vector>

namespace slash {
namespace {

constexpr std::size_t kChunkSize = 1024;

void run_for(std::size_t count, jobs::Pool* pool, const std::function<void(std::size_t)>& fn) {
    if (pool != nullptr && pool->thread_count() > 0 && count > 1) {
        pool->parallel_for(count, fn);
        return;
    }
    for (std::size_t i = 0; i < count; ++i) {
        fn(i);
    }
}

void spmv(const SparseMatrix& a, std::span<const double> x, std::span<double> y, jobs::Pool* pool) {
    const auto n = static_cast<std::size_t>(a.size);
    run_for(n, pool, [&](std::size_t row) {
        const int begin = a.row_start[row];
        const int end = a.row_start[row + 1];
        double sum = 0.0;
        for (int idx = begin; idx < end; ++idx) {
            sum += a.values[static_cast<std::size_t>(idx)] *
                   x[static_cast<std::size_t>(a.columns[static_cast<std::size_t>(idx)])];
        }
        y[row] = sum;
    });
}

}

double ordered_sum(std::span<const double> values) {
    if (values.empty()) {
        return 0.0;
    }
    const std::size_t chunks = (values.size() + kChunkSize - 1) / kChunkSize;
    std::vector<double> totals(chunks, 0.0);
    for (std::size_t c = 0; c < chunks; ++c) {
        const std::size_t begin = c * kChunkSize;
        const std::size_t end = std::min(begin + kChunkSize, values.size());
        double s = 0.0;
        for (std::size_t i = begin; i < end; ++i) {
            s += values[i];
        }
        totals[c] = s;
    }
    double total = 0.0;
    for (const double part : totals) {
        total += part;
    }
    return total;
}

double ordered_dot(std::span<const double> a, std::span<const double> b) {
    const std::size_t n = std::min(a.size(), b.size());
    if (n == 0) {
        return 0.0;
    }
    const std::size_t chunks = (n + kChunkSize - 1) / kChunkSize;
    std::vector<double> totals(chunks, 0.0);
    for (std::size_t c = 0; c < chunks; ++c) {
        const std::size_t begin = c * kChunkSize;
        const std::size_t end = std::min(begin + kChunkSize, n);
        double s = 0.0;
        for (std::size_t i = begin; i < end; ++i) {
            s += a[i] * b[i];
        }
        totals[c] = s;
    }
    double total = 0.0;
    for (const double part : totals) {
        total += part;
    }
    return total;
}

double& DenseMatrix::at(int r, int c) {
    return values[static_cast<std::size_t>(r) * static_cast<std::size_t>(cols) +
                  static_cast<std::size_t>(c)];
}

double DenseMatrix::at(int r, int c) const {
    return values[static_cast<std::size_t>(r) * static_cast<std::size_t>(cols) +
                  static_cast<std::size_t>(c)];
}

Result<std::vector<double>> solve_spd(DenseMatrix a, std::span<const double> b) {
    if (a.rows != a.cols || a.rows < 0 ||
        a.values.size() != static_cast<std::size_t>(a.rows) * static_cast<std::size_t>(a.cols) ||
        b.size() != static_cast<std::size_t>(a.rows)) {
        return make_error(ErrorCode::InvalidArgument, "invalid dimensions for solve_spd");
    }
    const int n = a.rows;
    std::vector<double> l(static_cast<std::size_t>(n) * static_cast<std::size_t>(n), 0.0);
    const auto lat = [&](int r, int c) -> double& {
        return l[static_cast<std::size_t>(r) * static_cast<std::size_t>(n) +
                 static_cast<std::size_t>(c)];
    };

    for (int i = 0; i < n; ++i) {
        for (int j = 0; j <= i; ++j) {
            double sum = a.at(i, j);
            for (int k = 0; k < j; ++k) {
                sum -= lat(i, k) * lat(j, k);
            }
            if (i == j) {
                if (!(sum > 0.0) || !std::isfinite(sum)) {
                    return make_error(ErrorCode::InvalidArgument,
                                      "not positive definite at row " + std::to_string(i));
                }
                lat(i, j) = std::sqrt(sum);
            } else {
                lat(i, j) = sum / lat(j, j);
            }
        }
    }

    std::vector<double> y(static_cast<std::size_t>(n), 0.0);
    for (int i = 0; i < n; ++i) {
        double sum = b[static_cast<std::size_t>(i)];
        for (int k = 0; k < i; ++k) {
            sum -= lat(i, k) * y[static_cast<std::size_t>(k)];
        }
        y[static_cast<std::size_t>(i)] = sum / lat(i, i);
    }

    std::vector<double> x(static_cast<std::size_t>(n), 0.0);
    for (int i = n - 1; i >= 0; --i) {
        double sum = y[static_cast<std::size_t>(i)];
        for (int k = i + 1; k < n; ++k) {
            sum -= lat(k, i) * x[static_cast<std::size_t>(k)];
        }
        x[static_cast<std::size_t>(i)] = sum / lat(i, i);
    }
    return x;
}

Result<std::vector<double>> least_squares(const DenseMatrix& a, std::span<const double> b,
                                          double ridge) {
    if (a.rows < 0 || a.cols < 0 ||
        a.values.size() != static_cast<std::size_t>(a.rows) * static_cast<std::size_t>(a.cols) ||
        b.size() != static_cast<std::size_t>(a.rows)) {
        return make_error(ErrorCode::InvalidArgument, "invalid dimensions for least_squares");
    }
    const int m = a.rows;
    const int n = a.cols;
    DenseMatrix gram;
    gram.rows = n;
    gram.cols = n;
    gram.values.assign(static_cast<std::size_t>(n) * static_cast<std::size_t>(n), 0.0);
    std::vector<double> rhs(static_cast<std::size_t>(n), 0.0);

    std::vector<double> col_i(static_cast<std::size_t>(m), 0.0);
    std::vector<double> col_j(static_cast<std::size_t>(m), 0.0);
    for (int i = 0; i < n; ++i) {
        for (int r = 0; r < m; ++r) {
            col_i[static_cast<std::size_t>(r)] = a.at(r, i);
        }
        rhs[static_cast<std::size_t>(i)] = ordered_dot(col_i, b);
        for (int j = i; j < n; ++j) {
            for (int r = 0; r < m; ++r) {
                col_j[static_cast<std::size_t>(r)] = a.at(r, j);
            }
            double val = ordered_dot(col_i, col_j);
            if (i == j) {
                val += ridge;
            }
            gram.at(i, j) = val;
            gram.at(j, i) = val;
        }
    }
    return solve_spd(std::move(gram), rhs);
}

SymmetricEigen symmetric_eigen(DenseMatrix a, int sweeps) {
    SymmetricEigen out;
    if (a.rows != a.cols || a.rows <= 0) {
        return out;
    }
    const int n = a.rows;
    DenseMatrix v;
    v.rows = n;
    v.cols = n;
    v.values.assign(static_cast<std::size_t>(n) * static_cast<std::size_t>(n), 0.0);
    for (int i = 0; i < n; ++i) {
        v.at(i, i) = 1.0;
    }

    for (int sweep = 0; sweep < sweeps; ++sweep) {
        for (int p = 0; p < n - 1; ++p) {
            for (int q = p + 1; q < n; ++q) {
                const double apq = a.at(p, q);
                const double app = a.at(p, p);
                const double aqq = a.at(q, q);
                const double scale = std::max(std::abs(app), std::abs(aqq));
                if (apq == 0.0 || (scale > 0.0 && std::abs(apq) <= 1e-15 * scale)) {
                    continue;
                }
                const double tau = (aqq - app) / (2.0 * apq);
                const double t = tau >= 0.0 ? (1.0 / (tau + std::sqrt(1.0 + (tau * tau))))
                                            : (-1.0 / (-tau + std::sqrt(1.0 + (tau * tau))));
                const double c = 1.0 / std::sqrt(1.0 + (t * t));
                const double s = t * c;

                a.at(p, p) = app - (t * apq);
                a.at(q, q) = aqq + (t * apq);
                a.at(p, q) = 0.0;
                a.at(q, p) = 0.0;

                for (int r = 0; r < n; ++r) {
                    if (r == p || r == q) {
                        continue;
                    }
                    const double arp = a.at(r, p);
                    const double arq = a.at(r, q);
                    const double nrp = (c * arp) - (s * arq);
                    const double nrq = (s * arp) + (c * arq);
                    a.at(r, p) = nrp;
                    a.at(p, r) = nrp;
                    a.at(r, q) = nrq;
                    a.at(q, r) = nrq;
                }
                for (int r = 0; r < n; ++r) {
                    const double vrp = v.at(r, p);
                    const double vrq = v.at(r, q);
                    v.at(r, p) = (c * vrp) - (s * vrq);
                    v.at(r, q) = (s * vrp) + (c * vrq);
                }
            }
        }
    }

    std::vector<int> order(static_cast<std::size_t>(n));
    std::iota(order.begin(), order.end(), 0);
    std::ranges::stable_sort(order, [&](int lhs, int rhs) {
        const double dl = a.at(lhs, lhs);
        const double dr = a.at(rhs, rhs);
        if (dl != dr) {
            return dl > dr;
        }
        return lhs < rhs;
    });

    out.values.resize(static_cast<std::size_t>(n));
    out.vectors.rows = n;
    out.vectors.cols = n;
    out.vectors.values.assign(static_cast<std::size_t>(n) * static_cast<std::size_t>(n), 0.0);

    for (int col = 0; col < n; ++col) {
        const int src = order[static_cast<std::size_t>(col)];
        out.values[static_cast<std::size_t>(col)] = a.at(src, src);
        double norm_sq = 0.0;
        double max_abs = -1.0;
        double max_val = 1.0;
        for (int r = 0; r < n; ++r) {
            const double val = v.at(r, src);
            norm_sq += val * val;
            if (std::abs(val) > max_abs) {
                max_abs = std::abs(val);
                max_val = val;
            }
        }
        const double inv_norm = norm_sq > 0.0 ? (1.0 / std::sqrt(norm_sq)) : 1.0;
        const double sign = max_val < 0.0 ? -1.0 : 1.0;
        for (int r = 0; r < n; ++r) {
            out.vectors.at(r, col) = v.at(r, src) * inv_norm * sign;
        }
    }
    return out;
}

void conjugate_gradient(const SparseMatrix& a, std::span<const double> b, std::span<double> x,
                        int iterations, jobs::Pool* pool) {
    if (a.size <= 0 || iterations <= 0) {
        return;
    }
    const auto n = static_cast<std::size_t>(a.size);
    if (b.size() != n || x.size() != n || a.row_start.size() != n + 1) {
        return;
    }

    std::vector<double> inv_diag(n, 1.0);
    run_for(n, pool, [&](std::size_t row) {
        const int begin = a.row_start[row];
        const int end = a.row_start[row + 1];
        for (int idx = begin; idx < end; ++idx) {
            if (static_cast<std::size_t>(a.columns[static_cast<std::size_t>(idx)]) == row) {
                const double d = a.values[static_cast<std::size_t>(idx)];
                inv_diag[row] = std::abs(d) > 1e-30 ? (1.0 / d) : 1.0;
                break;
            }
        }
    });

    std::vector<double> ap(n, 0.0);
    std::vector<double> r(n, 0.0);
    std::vector<double> z(n, 0.0);
    std::vector<double> p(n, 0.0);

    spmv(a, x, ap, pool);
    run_for(n, pool, [&](std::size_t i) {
        r[i] = b[i] - ap[i];
        z[i] = inv_diag[i] * r[i];
        p[i] = z[i];
    });

    const auto residual_is_zero = [&]() {
        return std::ranges::all_of(r, [](double rv) { return rv == 0.0; });
    };

    double rz = ordered_dot(r, z);
    for (int iter = 0; iter < iterations; ++iter) {
        if (residual_is_zero()) {
            break;
        }
        spmv(a, p, ap, pool);
        const double pap = ordered_dot(p, ap);
        if (pap == 0.0) {
            break;
        }
        const double alpha = rz / pap;
        run_for(n, pool, [&](std::size_t i) {
            x[i] += alpha * p[i];
            r[i] -= alpha * ap[i];
            z[i] = inv_diag[i] * r[i];
        });
        if (residual_is_zero()) {
            break;
        }
        const double rz_next = ordered_dot(r, z);
        if (rz == 0.0) {
            break;
        }
        const double beta = rz_next / rz;
        run_for(n, pool, [&](std::size_t i) { p[i] = z[i] + (beta * p[i]); });
        rz = rz_next;
    }
}

}
