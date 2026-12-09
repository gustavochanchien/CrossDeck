#pragma once

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace calc {

struct EvalResult {
  bool ok = false;
  double value = 0.0;
  std::string formatted;
  std::string error;
};

namespace detail {

class Parser {
 public:
  Parser(const std::string& src, const double lastAns) : s(src), ans(lastAns) {}

  bool parse(double& out, std::string& errOut) {
    skipWs();
    if (pos >= s.size()) {
      errOut = "Empty";
      return false;
    }
    const double v = parseExpr();
    skipWs();
    if (!err.empty()) {
      errOut = err;
      return false;
    }
    if (pos < s.size()) {
      errOut = "Syntax error";
      return false;
    }
    if (!std::isfinite(v)) {
      errOut = "Math error";
      return false;
    }
    out = v;
    return true;
  }

 private:
  const std::string& s;
  double ans = 0.0;
  size_t pos = 0;
  int depth = 0;
  std::string err;

  void skipWs() {
    while (pos < s.size() && (s[pos] == ' ' || s[pos] == '\t')) pos++;
  }

  bool match(const char c) {
    skipWs();
    if (pos < s.size() && s[pos] == c) {
      pos++;
      return true;
    }
    return false;
  }

  bool matchWord(const char* word) {
    skipWs();
    const size_t n = std::strlen(word);
    if (pos + n <= s.size() && s.compare(pos, n, word) == 0) {
      pos += n;
      return true;
    }
    return false;
  }

  double parseExpr() {
    double v = parseTerm();
    while (err.empty()) {
      if (match('+')) {
        v += parseTerm();
      } else if (match('-')) {
        v -= parseTerm();
      } else {
        break;
      }
    }
    return v;
  }

  double parseTerm() {
    double v = parsePower();
    while (err.empty()) {
      if (match('*')) {
        v *= parsePower();
      } else if (match('/')) {
        const double d = parsePower();
        if (d == 0.0) {
          err = "Div by 0";
          return 0.0;
        }
        v /= d;
      } else if (match('%')) {
        const double d = parsePower();
        if (d == 0.0) {
          err = "Div by 0";
          return 0.0;
        }
        v = std::fmod(v, d);
      } else {
        break;
      }
    }
    return v;
  }

  double parsePower() {
    const double base = parseUnary();
    if (err.empty() && match('^')) {
      const double exp = parsePower();  // right-associative
      return std::pow(base, exp);
    }
    return base;
  }

  double parseUnary() {
    if (match('+')) return parseUnary();
    if (match('-')) return -parseUnary();
    return parsePrimary();
  }

  double parsePrimary() {
    skipWs();
    if (++depth > 32) {
      err = "Too deep";
      return 0.0;
    }
    double val = 0.0;
    if (match('(')) {
      val = parseExpr();
      if (!match(')')) err = "Missing )";
    } else if (matchWord("sqrt(")) {
      const double x = parseExpr();
      if (!match(')')) err = "Missing )";
      else if (x < 0.0) err = "Domain err";
      else val = std::sqrt(x);
    } else if (matchWord("sin(")) {
      const double x = parseExpr();
      if (!match(')')) err = "Missing )";
      else val = std::sin(x * 3.14159265358979323846 / 180.0);  // degrees for practical calculator UX
    } else if (matchWord("cos(")) {
      const double x = parseExpr();
      if (!match(')')) err = "Missing )";
      else val = std::cos(x * 3.14159265358979323846 / 180.0);
    } else if (matchWord("tan(")) {
      const double x = parseExpr();
      if (!match(')')) err = "Missing )";
      else val = std::tan(x * 3.14159265358979323846 / 180.0);
    } else if (matchWord("ln(")) {
      const double x = parseExpr();
      if (!match(')')) err = "Missing )";
      else if (x <= 0.0) err = "Domain err";
      else val = std::log(x);
    } else if (matchWord("ANS")) {
      val = ans;
    } else if (matchWord("pi")) {
      val = 3.14159265358979323846;
    } else {
      const char* start = s.c_str() + pos;
      char* end = nullptr;
      val = std::strtod(start, &end);
      if (end == start) {
        err = "Syntax error";
        depth--;
        return 0.0;
      }
      pos = static_cast<size_t>(end - s.c_str());
    }
    depth--;
    return val;
  }
};

}  // namespace detail

inline std::string formatNumber(double v) {
  if (std::fabs(v) < 1e-12) v = 0.0;
  char buf[32];
  std::snprintf(buf, sizeof(buf), "%.10g", v);
  return std::string(buf);
}

inline EvalResult evaluate(const std::string& expr, const double lastAns = 0.0) {
  EvalResult r;
  detail::Parser p(expr, lastAns);
  if (p.parse(r.value, r.error)) {
    r.ok = true;
    r.formatted = formatNumber(r.value);
  }
  return r;
}

}  // namespace calc
