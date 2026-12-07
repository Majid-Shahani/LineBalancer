/// @file rng.cpp
/// @brief Implementation of `LineSimulator:rng`.
module LineSimulator;

import std;

namespace LS {

namespace {

constexpr double truncLo{0.5};
constexpr double truncHi{static_cast<double>(maxDuration) + 0.5};
constexpr double pMin{0x1.0p-53};
constexpr double pMax{1.0 - 0x1.0p-53};
constexpr double invSqrt2Pi{0.39894228040143267794};

double normalPdf(double t) noexcept { return invSqrt2Pi * std::exp(-0.5 * t * t); }

double cdf(const DurationParams& d, double x) noexcept {
  switch (d.kind) {
  case DurKind::Normal:
    return normalCdf((x - d.p1) / d.p2);
  case DurKind::Lognormal:
    return normalCdf((std::log(x) - d.p1) / d.p2);
  case DurKind::Exponential:
    return -std::expm1(-x / d.p1);
  case DurKind::Constant:
    break;
  }
  return 0.0;
}

double quantile(const DurationParams& d, double p) noexcept {
  switch (d.kind) {
  case DurKind::Normal:
    return d.p1 + d.p2 * normalQuantile(p);
  case DurKind::Lognormal:
    return std::exp(d.p1 + d.p2 * normalQuantile(p));
  case DurKind::Exponential:
    return -d.p1 * std::log1p(-p);
  case DurKind::Constant:
    break;
  }
  return static_cast<double>(d.constVal);
}

} // namespace

double normalCdf(double t) noexcept {
  return 0.5 * std::erfc(-t / std::numbers::sqrt2);
}

double normalQuantile(double p) noexcept {
  // Wichura (1988), Algorithm AS 241, PPND16.
  const double q{p - 0.5};
  if (std::abs(q) <= 0.425) {
    const double r{0.180625 - q * q};
    return q *
           (((((((r * 2509.0809287301226727 + 33430.575583588128105) * r +
                 67265.770927008700853) * r + 45921.953931549871457) * r +
               13731.693765509461125) * r + 1971.5909503065514427) * r +
             133.14166789178437745) * r + 3.387132872796366608) /
           (((((((r * 5226.495278852545925 + 28729.085735721942674) * r +
                 39307.89580009271061) * r + 21213.794301586595867) * r +
               5394.1960214247511077) * r + 687.1870074920579083) * r +
             42.313330701600911252) * r + 1.0);
  }
  double r{q < 0 ? p : 1.0 - p};
  r = std::sqrt(-std::log(r));
  double val{};
  if (r <= 5.0) {
    r -= 1.6;
    val = (((((((r * 7.7454501427834140764e-4 + 0.0227238449892691845833) * r +
                0.24178072517745061177) * r + 1.27045825245236838258) * r +
              3.64784832476320460504) * r + 5.7694972214606914055) * r +
            4.6303378461565452959) * r + 1.42343711074968357734) /
          (((((((r * 1.05075007164441684324e-9 + 5.475938084995344946e-4) * r +
                0.0151986665636164571966) * r + 0.14810397642748007459) * r +
              0.68976733498510000455) * r + 1.6763848301838038494) * r +
            2.05319162663775882187) * r + 1.0);
  } else {
    r -= 5.0;
    val = (((((((r * 2.01033439929228813265e-7 + 2.71155556874348757815e-5) * r +
                0.0012426609473880784386) * r + 0.026532189526576123093) * r +
              0.29656057182850489123) * r + 1.7848265399172913358) * r +
            5.4637849111641143699) * r + 6.6579046435011037772) /
          (((((((r * 2.04426310338993978564e-15 + 1.4215117583164458887e-7) * r +
                1.8463183175100546818e-5) * r + 7.868691311456132591e-4) * r +
              0.0148753612908506148525) * r + 0.13692988092273580531) * r +
            0.59983220655588793769) * r + 1.0);
  }
  return q < 0 ? -val : val;
}

DurationParams makeDuration(Dist dist, std::uint32_t mean,
                            std::uint32_t sd) noexcept {
  DurationParams d;
  d.constVal = mean;
  const double m{static_cast<double>(mean)};
  const double s{static_cast<double>(sd)};
  switch (dist) {
  case Dist::Exponential:
    d.kind = DurKind::Exponential;
    d.p1 = m;
    break;
  case Dist::Normal:
    if (sd == 0)
      return d;
    d.kind = DurKind::Normal;
    d.p1 = m;
    d.p2 = s;
    break;
  case Dist::Lognormal: {
    if (sd == 0)
      return d;
    d.kind = DurKind::Lognormal;
    const double cv{s / m};
    const double var{std::log1p(cv * cv)};
    d.p2 = std::sqrt(var);
    d.p1 = std::log(m) - var / 2.0;
    break;
  }
  }
  d.cdfLo = cdf(d, truncLo);
  d.cdfHi = cdf(d, truncHi);
  return d;
}

std::uint32_t sampleDuration(const DurationParams& d, double u) noexcept {
  if (d.kind == DurKind::Constant)
    return d.constVal;
  const double p{std::clamp(d.cdfLo + u * (d.cdfHi - d.cdfLo), pMin, pMax)};
  const double x{std::floor(quantile(d, p) + 0.5)};
  if (!(x >= 1.0)) // also catches NaN
    return 1;
  if (x >= static_cast<double>(maxDuration))
    return maxDuration;
  return static_cast<std::uint32_t>(x);
}

double effectiveMean(const DurationParams& d) noexcept {
  const double a{truncLo};
  const double b{truncHi};
  switch (d.kind) {
  case DurKind::Constant:
    return static_cast<double>(d.constVal);
  case DurKind::Normal: {
    const double al{(a - d.p1) / d.p2};
    const double be{(b - d.p1) / d.p2};
    return d.p1 + d.p2 * (normalPdf(al) - normalPdf(be)) /
                      (normalCdf(be) - normalCdf(al));
  }
  case DurKind::Lognormal: {
    const double al{(std::log(a) - d.p1) / d.p2};
    const double be{(std::log(b) - d.p1) / d.p2};
    return std::exp(d.p1 + d.p2 * d.p2 / 2.0) *
           (normalCdf(be - d.p2) - normalCdf(al - d.p2)) /
           (normalCdf(be) - normalCdf(al));
  }
  case DurKind::Exponential: {
    const double ea{std::exp(-a / d.p1)};
    const double eb{std::exp(-b / d.p1)};
    return d.p1 + (a * ea - b * eb) / (ea - eb);
  }
  }
  return 0.0;
}

} // namespace LS
