#pragma once
#include <ossia/detail/hash_map.hpp>
#include <ossia/detail/small_vector.hpp>
#include <ossia/math/math_expression.hpp>

#include <boost/algorithm/string/replace.hpp>

#include <QDebug>

#include <algorithm>
#include <optional>
#include <string>
#include <vector>

namespace score::gfx
{
/**
 * Values of the size and dispatch expressions of a compute shader. The values
 * of the variables are gathered without exprtk, and an expression is only
 * compiled again when one of them changed: compiling every expression every
 * frame costs about 60 us of CPU per filter node.
 */
class CsfExpressionCache
{
public:
  using Values = ossia::small_pod_vector<double, 16>;

  /**
   * The value of `expr`, nothing when it does not compile.
   *
   * `registerVariables(sink, values)` appends the value of each variable in
   * scope to `values` and calls `sink.add_constant(name, double&)` with it. The
   * sink is an ossia::math_expression, which keeps the references, or one that
   * ignores them. `count` is at least how many variables there are: `values`
   * must not reallocate meanwhile.
   */
  template <typename Register>
  std::optional<double>
  evaluate(const std::string& expr, std::size_t count, const Register& registerVariables)
  {
    auto& data = m_values;
    data.clear();
    data.reserve(count);
    {
      ValuesOnly sink;
      registerVariables(sink, data);
    }
    auto& cached = m_entries[expr];
    if(cached.evaluated
       && std::equal(
           data.begin(), data.end(), cached.values.begin(), cached.values.end()))
      return cached.result;

    ossia::math_expression e;
    Values bound;
    bound.reserve(count);
    registerVariables(e, bound);
    auto eval_expr = expr;
    boost::algorithm::replace_all(eval_expr, "$", "var_");
    e.register_symbol_table();
    std::optional<double> result;
    if(e.set_expression(eval_expr))
      result = e.value();
    else
      qDebug() << "CSF expression failed:" << e.error().c_str() << eval_expr.c_str();
    cached.values.assign(data.begin(), data.end());
    cached.result = result;
    cached.evaluated = true;
    return result;
  }

private:
  //! Stands in for ossia::math_expression where only the values matter
  struct ValuesOnly
  {
    template <typename Name>
    void add_constant(Name&&, double&) noexcept
    {
    }
  };

  struct Entry
  {
    std::vector<double> values;
    std::optional<double> result;
    //! `result` is what the expression gave for `values`: an entry that was
    //! never evaluated has no values either, like an expression with no
    //! variable in scope.
    bool evaluated{false};
  };
  ossia::hash_map<std::string, Entry> m_entries;
  //! Of the evaluation at hand: with many variables in scope, allocated once.
  Values m_values;
};
}
