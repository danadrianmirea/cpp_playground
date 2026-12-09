#pragma once

// Second generation of the expression evaluator: the string is turned into a
// token stream, the token stream into an explicit AST (std::variant), and the
// AST is evaluated with std::visit. Compared to expressionEvaluator.hpp it adds
//   * a real AST, so an expression can be printed, inspected and rewritten,
//   * named variables (with read-only mathematical constants),
//   * builtin functions with arity and domain checks,
//   * non-throwing error reporting through std::expected instead of exceptions.
// It lives in the nested namespace adi_expr::engine so both engines can be
// included by the same translation unit without clashing.

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <expected>
#include <functional>
#include <iostream>
#include <istream>
#include <memory>
#include <numbers>
#include <optional>
#include <ostream>
#include <set>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

#include "calculator.hpp"

namespace adi_expr::engine {

// ---------------------------------------------------------------------------
// Tokens
// ---------------------------------------------------------------------------

enum class TokenType
{
    Number,
    Identifier,
    Plus,
    Minus,
    Star,
    Slash,
    Percent,
    Caret,
    LParen,
    RParen,
    Comma,
    Assign,
    End
};

struct Token
{
    TokenType type;
    double value;          // only meaningful for TokenType::Number
    std::string_view text; // only meaningful for TokenType::Identifier
    std::size_t pos;       // byte offset in the source text
};

// Human readable token name, used to build parser diagnostics.
constexpr std::string_view tokenName(TokenType type)
{
    switch (type)
    {
        case TokenType::Number: return "number";
        case TokenType::Identifier: return "identifier";
        case TokenType::Plus: return "'+'";
        case TokenType::Minus: return "'-'";
        case TokenType::Star: return "'*'";
        case TokenType::Slash: return "'/'";
        case TokenType::Percent: return "'%'";
        case TokenType::Caret: return "'^'";
        case TokenType::LParen: return "'('";
        case TokenType::RParen: return "')'";
        case TokenType::Comma: return "','";
        case TokenType::Assign: return "'='";
        case TokenType::End: return "end of expression";
    }
    return "token";
}

// Printable representation of a binary/unary operator.
constexpr std::string_view operatorSymbol(TokenType type)
{
    switch (type)
    {
        case TokenType::Plus: return "+";
        case TokenType::Minus: return "-";
        case TokenType::Star: return "*";
        case TokenType::Slash: return "/";
        case TokenType::Percent: return "%";
        case TokenType::Caret: return "^";
        default: return "?";
    }
}

// ---------------------------------------------------------------------------
// Errors
// ---------------------------------------------------------------------------

// The whole engine reports failures through this single type: no exceptions
// cross the public API, which keeps the error path visible at the call site.
struct EngineError
{
    enum class Kind
    {
        Parse,
        Evaluate
    };

    Kind kind = Kind::Parse;
    std::size_t pos = 0; // byte offset of the offending token
    std::string message;
};

inline std::unexpected<EngineError> parseError(std::size_t pos, std::string message)
{
    return std::unexpected<EngineError>(
        EngineError{EngineError::Kind::Parse, pos, std::move(message)});
}

inline std::unexpected<EngineError> evalError(std::size_t pos, std::string message)
{
    return std::unexpected<EngineError>(
        EngineError{EngineError::Kind::Evaluate, pos, std::move(message)});
}

// ---------------------------------------------------------------------------
// AST
// ---------------------------------------------------------------------------

struct Expr;
using ExprPtr = std::unique_ptr<Expr>;

struct NumberExpr
{
    double value;
};

struct VariableExpr
{
    std::string name;
    std::size_t pos;
};

// Only produced for a top level "name = expression" statement.
struct AssignExpr
{
    std::string name;
    std::size_t pos;
    ExprPtr value;
};

struct UnaryExpr
{
    TokenType op;
    std::size_t pos;
    ExprPtr operand;
};

struct BinaryExpr
{
    TokenType op;
    std::size_t pos;
    ExprPtr lhs;
    ExprPtr rhs;
};

struct CallExpr
{
    std::string callee;
    std::size_t pos;
    std::vector<ExprPtr> args;
};

// A node in the tree. The wrapper struct exists only because the variant needs
// complete alternatives while the nodes themselves hold unique_ptr<Expr>; the
// forward declaration keeps the recursion legal. Evaluation and printing call
// std::visit on `expr.node`.
using ExprVariant =
    std::variant<NumberExpr, VariableExpr, AssignExpr, UnaryExpr, BinaryExpr, CallExpr>;

struct Expr
{
    ExprVariant node;
};

// The single place where heap allocated nodes are created.
template <typename Node>
ExprPtr makeNode(Node node)
{
    return std::make_unique<Expr>(Expr{ExprVariant{std::move(node)}});
}

// Operator binding powers, shared by the parser and the printer so that the
// printed form always re-parses into the same tree. Unary operators sit between
// '*' and '^', which makes -2^2 mean -(2^2) exactly like the first engine.
inline constexpr int kUnaryPrec = 25;

constexpr int precedence(TokenType type)
{
    switch (type)
    {
        case TokenType::Caret: return 30;
        case TokenType::Star:
        case TokenType::Slash:
        case TokenType::Percent: return 20;
        case TokenType::Plus:
        case TokenType::Minus: return 10;
        default: return 0;
    }
}

constexpr bool isRightAssociative(TokenType type)
{
    return type == TokenType::Caret;
}

constexpr bool isBinary(TokenType type)
{
    return type == TokenType::Plus || type == TokenType::Minus || type == TokenType::Star ||
           type == TokenType::Slash || type == TokenType::Percent || type == TokenType::Caret;
}

// ---------------------------------------------------------------------------
// Lexer
// ---------------------------------------------------------------------------

// Scans a number: digits, an optional fraction and an optional exponent.
inline std::expected<Token, EngineError> scanNumber(std::string_view input, std::size_t& i)
{
    const std::size_t start = i;
    const std::size_t n = input.size();
    bool seenDigit = false;
    bool seenDot = false;

    while (i < n)
    {
        const char c = input[i];
        if (std::isdigit(static_cast<unsigned char>(c)))
        {
            seenDigit = true;
            ++i;
        }
        else if (c == '.' && !seenDot)
        {
            seenDot = true;
            ++i;
        }
        else
        {
            break;
        }
    }

    if (!seenDigit)
    {
        return parseError(start, "Invalid number");
    }

    // Optional exponent: 1e3, 1.5E-2, ...
    if (i < n && (input[i] == 'e' || input[i] == 'E'))
    {
        std::size_t lookahead = i + 1;
        if (lookahead < n && (input[lookahead] == '+' || input[lookahead] == '-'))
        {
            ++lookahead;
        }
        if (lookahead < n && std::isdigit(static_cast<unsigned char>(input[lookahead])))
        {
            i = lookahead;
            while (i < n && std::isdigit(static_cast<unsigned char>(input[i])))
            {
                ++i;
            }
        }
    }

    const std::string text(input.substr(start, i - start));
    double value = 0.0;
    try
    {
        value = std::stod(text);
    }
    catch (const std::exception&)
    {
        return parseError(start, "Number out of range: " + text);
    }
    return Token{TokenType::Number, value, {}, start};
}

// Turns the source text into a flat token stream whose last token is always
// TokenType::End, so the parser never has to bounds check.
inline std::expected<std::vector<Token>, EngineError> tokenize(std::string_view input)
{
    std::vector<Token> tokens;
    std::size_t i = 0;
    const std::size_t n = input.size();

    while (i < n)
    {
        const char c = input[i];
        if (std::isspace(static_cast<unsigned char>(c)))
        {
            ++i;
            continue;
        }

        const bool startsNumber =
            std::isdigit(static_cast<unsigned char>(c)) ||
            (c == '.' && i + 1 < n &&
             std::isdigit(static_cast<unsigned char>(input[i + 1])));
        if (startsNumber)
        {
            auto number = scanNumber(input, i);
            if (!number)
            {
                return std::unexpected<EngineError>(std::move(number.error()));
            }
            tokens.push_back(*number);
            continue;
        }

        if (std::isalpha(static_cast<unsigned char>(c)) || c == '_')
        {
            const std::size_t start = i;
            while (i < n && (std::isalnum(static_cast<unsigned char>(input[i])) || input[i] == '_'))
            {
                ++i;
            }
            const std::string_view text = input.substr(start, i - start);
            tokens.push_back(Token{TokenType::Identifier, 0.0, text, start});
            continue;
        }

        TokenType type;
        switch (c)
        {
            case '+': type = TokenType::Plus; break;
            case '-': type = TokenType::Minus; break;
            case '*': type = TokenType::Star; break;
            case '/': type = TokenType::Slash; break;
            case '%': type = TokenType::Percent; break;
            case '^': type = TokenType::Caret; break;
            case '(': type = TokenType::LParen; break;
            case ')': type = TokenType::RParen; break;
            case ',': type = TokenType::Comma; break;
            case '=': type = TokenType::Assign; break;
            default:
                return parseError(i, "Unexpected character '" + std::string(1, c) + "'");
        }
        tokens.push_back(Token{type, 0.0, {}, i});
        ++i;
    }

    tokens.push_back(Token{TokenType::End, 0.0, {}, n});
    return tokens;
}

// ---------------------------------------------------------------------------
// Parser (Pratt / precedence climbing) building an AST
// ---------------------------------------------------------------------------

class Parser
{
public:
    static std::expected<ExprPtr, EngineError> parse(const std::vector<Token>& tokens)
    {
        Parser parser(tokens);
        return parser.run();
    }

private:
    explicit Parser(const std::vector<Token>& tokens) : tokens_(tokens) {}

    const Token& peek() const { return tokens_[index_]; }
    const Token& peekNext() const { return tokens_[index_ + 1]; }
    const Token& advance() { return tokens_[index_++]; }

    static std::unexpected<EngineError> fail(std::size_t pos, std::string message)
    {
        return parseError(pos, std::move(message));
    }

    std::expected<ExprPtr, EngineError> run()
    {
        auto statement = parseStatement();
        if (!statement)
        {
            return std::unexpected<EngineError>(std::move(statement.error()));
        }
        if (peek().type != TokenType::End)
        {
            return fail(peek().pos, "Unexpected " + std::string(tokenName(peek().type)));
        }
        return statement;
    }

    // A statement is either "name = expression" or a plain expression.
    std::expected<ExprPtr, EngineError> parseStatement()
    {
        if (peek().type == TokenType::Identifier && peekNext().type == TokenType::Assign)
        {
            const Token name = advance();
            advance(); // '='
            auto value = parseExpr(0);
            if (!value)
            {
                return std::unexpected<EngineError>(std::move(value.error()));
            }
            return makeNode(AssignExpr{std::string(name.text), name.pos, std::move(*value)});
        }
        return parseExpr(0);
    }

    std::expected<ExprPtr, EngineError> parseExpr(int minBp)
    {
        auto prefix = parsePrefix();
        if (!prefix)
        {
            return std::unexpected<EngineError>(std::move(prefix.error()));
        }

        ExprPtr lhs = std::move(*prefix);
        for (;;)
        {
            const Token op = peek();
            if (!isBinary(op.type) || precedence(op.type) < minBp)
            {
                break;
            }
            advance();

            // Left associative operators recurse one level higher so that equal
            // precedence operators stay grouped to the left; right associative
            // ones recurse at their own level and therefore nest to the right.
            const int nextMin = precedence(op.type) + (isRightAssociative(op.type) ? 0 : 1);
            auto rhs = parseExpr(nextMin);
            if (!rhs)
            {
                return std::unexpected<EngineError>(std::move(rhs.error()));
            }
            lhs = makeNode(BinaryExpr{op.type, op.pos, std::move(lhs), std::move(*rhs)});
        }
        return lhs;
    }

    std::expected<ExprPtr, EngineError> parsePrefix()
    {
        const Token tok = peek();
        switch (tok.type)
        {
            case TokenType::Number:
            {
                advance();
                return makeNode(NumberExpr{tok.value});
            }
            case TokenType::Plus:
            case TokenType::Minus:
            {
                advance();
                auto operand = parseExpr(kUnaryPrec);
                if (!operand)
                {
                    return std::unexpected<EngineError>(std::move(operand.error()));
                }
                if (tok.type == TokenType::Plus)
                {
                    return operand; // unary plus is the identity
                }
                return makeNode(UnaryExpr{tok.type, tok.pos, std::move(*operand)});
            }
            case TokenType::LParen:
            {
                advance();
                auto inner = parseExpr(0);
                if (!inner)
                {
                    return std::unexpected<EngineError>(std::move(inner.error()));
                }
                if (peek().type != TokenType::RParen)
                {
                    return fail(peek().pos,
                                "Expected ')' but found " + std::string(tokenName(peek().type)));
                }
                advance();
                return inner; // parentheses only group, they do not create a node
            }
            case TokenType::Identifier:
                return parseIdentifier();
            case TokenType::End:
                return fail(tok.pos, "Unexpected end of expression");
            default:
                return fail(tok.pos, "Unexpected " + std::string(tokenName(tok.type)));
        }
    }

    // Either a variable reference or a function call.
    std::expected<ExprPtr, EngineError> parseIdentifier()
    {
        const Token name = advance();
        if (peek().type != TokenType::LParen)
        {
            return makeNode(VariableExpr{std::string(name.text), name.pos});
        }

        advance(); // '('
        std::vector<ExprPtr> args;
        if (peek().type != TokenType::RParen)
        {
            for (;;)
            {
                auto arg = parseExpr(0);
                if (!arg)
                {
                    return std::unexpected<EngineError>(std::move(arg.error()));
                }
                args.push_back(std::move(*arg));
                if (peek().type != TokenType::Comma)
                {
                    break;
                }
                advance();
            }
        }
        if (peek().type != TokenType::RParen)
        {
            return fail(peek().pos,
                        "Expected ')' to close the call to '" + std::string(name.text) + "'");
        }
        advance();
        return makeNode(CallExpr{std::string(name.text), name.pos, std::move(args)});
    }

    const std::vector<Token>& tokens_;
    std::size_t index_ = 0;
};

// ---------------------------------------------------------------------------
// Environment: named double values
// ---------------------------------------------------------------------------

// Holds the user variables. The mathematical constants pi, e and tau are
// seeded in the constructor and are read-only: assigning to them is an error,
// which is exactly the kind of rule a test can pin down.
class Environment
{
public:
    Environment()
    {
        values_.emplace("pi", std::numbers::pi);
        values_.emplace("e", std::numbers::e);
        // <numbers> has no tau constant, so derive it.
        values_.emplace("tau", 2.0 * std::numbers::pi);
    }

    static bool isConstant(std::string_view name)
    {
        return name == "pi" || name == "e" || name == "tau";
    }

    std::optional<double> find(std::string_view name) const
    {
        const auto it = values_.find(std::string(name));
        if (it == values_.end())
        {
            return std::nullopt;
        }
        return it->second;
    }

    // Returns false when the name is a read-only constant.
    bool set(std::string name, double value)
    {
        if (isConstant(name))
        {
            return false;
        }
        values_.insert_or_assign(std::move(name), value);
        return true;
    }

    // Sorted names of every visible binding, used by the REPL's "vars" command.
    std::vector<std::string> names() const
    {
        std::vector<std::string> result;
        result.reserve(values_.size());
        for (const auto& entry : values_)
        {
            result.push_back(entry.first);
        }
        std::sort(result.begin(), result.end());
        return result;
    }

private:
    std::unordered_map<std::string, double> values_;
};

// ---------------------------------------------------------------------------
// Builtin functions
// ---------------------------------------------------------------------------

using ArgList = std::span<const double>;

// A builtin either returns a value or a message describing a domain error. The
// caller attaches the position of the call, so the function itself does not
// need to know where it was invoked from.
using Function = std::function<std::expected<double, std::string>(ArgList)>;

inline constexpr std::size_t kVariadic = static_cast<std::size_t>(-1);

struct BuiltinFunction
{
    std::string_view name;
    std::size_t minArgs;
    std::size_t maxArgs; // kVariadic for "any number of arguments"
    Function fn;
};

// The function registry. Domain checks live in the lambdas so that bad input is
// reported as an error instead of silently becoming NaN or infinity. A plain
// array is used rather than a map: nothing is heap allocated (which keeps the
// unit test leak detector quiet) and eighteen entries make a linear scan free.
inline std::span<const BuiltinFunction> builtinFunctions()
{
    using Result = std::expected<double, std::string>;

    static const BuiltinFunction table[] = {
        {"sqrt", 1, 1, [](ArgList a) -> Result {
            if (a[0] < 0.0) return std::unexpected<std::string>("sqrt() of a negative value");
            return std::sqrt(a[0]); }},
        {"cbrt", 1, 1, [](ArgList a) -> Result { return std::cbrt(a[0]); }},
        {"abs", 1, 1, [](ArgList a) -> Result { return std::abs(a[0]); }},
        {"exp", 1, 1, [](ArgList a) -> Result { return std::exp(a[0]); }},
        {"log", 1, 1, [](ArgList a) -> Result {
            if (a[0] <= 0.0) return std::unexpected<std::string>("log() of a non-positive value");
            return std::log(a[0]); }},
        {"log10", 1, 1, [](ArgList a) -> Result {
            if (a[0] <= 0.0) return std::unexpected<std::string>("log10() of a non-positive value");
            return std::log10(a[0]); }},
        {"sin", 1, 1, [](ArgList a) -> Result { return std::sin(a[0]); }},
        {"cos", 1, 1, [](ArgList a) -> Result { return std::cos(a[0]); }},
        {"tan", 1, 1, [](ArgList a) -> Result { return std::tan(a[0]); }},
        {"floor", 1, 1, [](ArgList a) -> Result { return std::floor(a[0]); }},
        {"ceil", 1, 1, [](ArgList a) -> Result { return std::ceil(a[0]); }},
        {"round", 1, 1, [](ArgList a) -> Result { return std::round(a[0]); }},
        {"pow", 2, 2, [](ArgList a) -> Result { return std::pow(a[0], a[1]); }},
        {"hypot", 2, 2, [](ArgList a) -> Result { return std::hypot(a[0], a[1]); }},
        {"min", 1, kVariadic, [](ArgList a) -> Result {
            double best = a[0];
            for (double value : a) best = std::min(best, value);
            return best; }},
        {"max", 1, kVariadic, [](ArgList a) -> Result {
            double best = a[0];
            for (double value : a) best = std::max(best, value);
            return best; }},
        {"avg", 1, kVariadic, [](ArgList a) -> Result {
            double sum = 0.0;
            for (double value : a) sum += value;
            return sum / static_cast<double>(a.size()); }},
        {"clamp", 3, 3, [](ArgList a) -> Result {
            if (a[1] > a[2]) return std::unexpected<std::string>("clamp() called with low > high");
            return std::clamp(a[0], a[1], a[2]); }},
    };
    return table;
}

// Returns nullptr when the name is not a builtin.
inline const BuiltinFunction* findBuiltin(std::string_view name)
{
    for (const BuiltinFunction& function : builtinFunctions())
    {
        if (function.name == name)
        {
            return &function;
        }
    }
    return nullptr;
}

// ---------------------------------------------------------------------------
// Evaluation
// ---------------------------------------------------------------------------

// Small helper so several lambdas can be passed where the standard library
// expects a single visitor callable.
template <typename... Ts>
struct Overloaded : Ts...
{
    using Ts::operator()...;
};
template <typename... Ts>
Overloaded(Ts...) -> Overloaded<Ts...>;

// Bridges the throwing calculator helpers to the non-throwing engine: the zero
// divisor is checked here, so nothing in this file throws.
inline std::expected<double, EngineError> applyBinary(TokenType op, std::size_t pos, double a,
                                                     double b)
{
    switch (op)
    {
        case TokenType::Plus: return calculator::add(a, b);
        case TokenType::Minus: return calculator::subtract(a, b);
        case TokenType::Star: return calculator::multiply(a, b);
        case TokenType::Caret: return calculator::power(a, b);
        case TokenType::Slash:
            if (b == 0.0) return evalError(pos, "Division by zero");
            return calculator::divide(a, b);
        case TokenType::Percent:
            if (b == 0.0) return evalError(pos, "Modulus by zero");
            return calculator::modulus(a, b);
        default: break;
    }
    return evalError(pos, "Unsupported operator");
}

// Builds the "1 argument" / "2 to 3 arguments" / "at least 1 argument" texts
// used by arity diagnostics.
inline std::string describeArity(std::size_t minArgs, std::size_t maxArgs)
{
    const auto noun = [](std::size_t count) { return count == 1 ? " argument" : " arguments"; };
    if (maxArgs == kVariadic)
    {
        return "at least " + std::to_string(minArgs) + noun(minArgs);
    }
    if (minArgs == maxArgs)
    {
        return std::to_string(minArgs) + noun(minArgs);
    }
    return std::to_string(minArgs) + " to " + std::to_string(maxArgs) + noun(maxArgs);
}

// Evaluates an AST. The environment is passed by reference because assignment
// ("x = ...") mutates it; everything else is read-only.
inline std::expected<double, EngineError> eval(const Expr& expr, Environment& env)
{
    return std::visit(
        Overloaded{
            [](const NumberExpr& node) -> std::expected<double, EngineError> { return node.value; },
            [&](const VariableExpr& node) -> std::expected<double, EngineError> {
                const auto value = env.find(node.name);
                if (!value)
                {
                    return evalError(node.pos, "Undefined variable '" + node.name + "'");
                }
                return *value;
            },
            [&](const AssignExpr& node) -> std::expected<double, EngineError> {
                auto value = eval(*node.value, env);
                if (!value)
                {
                    return std::unexpected<EngineError>(std::move(value.error()));
                }
                if (!env.set(node.name, *value))
                {
                    return evalError(node.pos, "Cannot assign to the constant '" + node.name + "'");
                }
                return *value;
            },
            [&](const UnaryExpr& node) -> std::expected<double, EngineError> {
                auto operand = eval(*node.operand, env);
                if (!operand)
                {
                    return std::unexpected<EngineError>(std::move(operand.error()));
                }
                return node.op == TokenType::Minus ? calculator::negate(*operand) : *operand;
            },
            [&](const BinaryExpr& node) -> std::expected<double, EngineError> {
                auto lhs = eval(*node.lhs, env);
                if (!lhs)
                {
                    return std::unexpected<EngineError>(std::move(lhs.error()));
                }
                auto rhs = eval(*node.rhs, env);
                if (!rhs)
                {
                    return std::unexpected<EngineError>(std::move(rhs.error()));
                }
                return applyBinary(node.op, node.pos, *lhs, *rhs);
            },
            [&](const CallExpr& node) -> std::expected<double, EngineError> {
                const BuiltinFunction* function = findBuiltin(node.callee);
                if (function == nullptr)
                {
                    return evalError(node.pos, "Unknown function '" + node.callee + "'");
                }

                const std::size_t argc = node.args.size();
                if (argc < function->minArgs ||
                    (function->maxArgs != kVariadic && argc > function->maxArgs))
                {
                    const std::string expected =
                        describeArity(function->minArgs, function->maxArgs);
                    return evalError(node.pos, "Function '" + node.callee + "' expects " +
                                                   expected + " but got " + std::to_string(argc));
                }

                std::vector<double> values;
                values.reserve(argc);
                for (const ExprPtr& arg : node.args)
                {
                    auto value = eval(*arg, env);
                    if (!value)
                    {
                        return std::unexpected<EngineError>(std::move(value.error()));
                    }
                    values.push_back(*value);
                }

                auto result = function->fn(values);
                if (!result)
                {
                    return evalError(node.pos, "Function '" + node.callee + "': " + result.error());
                }
                return *result;
            },
        },
        expr.node);
}

// ---------------------------------------------------------------------------
// Printing
// ---------------------------------------------------------------------------

// Shortest representation that still reads back as the same double: "42",
// "3.14", "1e+30". std::to_chars avoids the iostream formatting state entirely.
inline std::string formatNumber(double value)
{
    std::string buffer(32, '\0');
    const auto result = std::to_chars(buffer.data(), buffer.data() + buffer.size(), value);
    if (result.ec != std::errc{})
    {
        return std::to_string(value);
    }
    buffer.resize(static_cast<std::size_t>(result.ptr - buffer.data()));
    return buffer;
}

// Binding power of a whole subtree, used to decide where parentheses are
// required. Atoms, variables and calls bind tighter than any operator.
inline int expressionPrecedence(const Expr& expr)
{
    if (const auto* binary = std::get_if<BinaryExpr>(&expr.node))
    {
        return precedence(binary->op);
    }
    if (std::holds_alternative<UnaryExpr>(expr.node))
    {
        return kUnaryPrec;
    }
    if (std::holds_alternative<AssignExpr>(expr.node))
    {
        return 0; // never printed as a nested operand
    }
    return 1000;
}

// Prints the tree back to source text. Because the printer only inserts the
// parentheses that are structurally necessary, parsing the output yields the
// very same tree - a property the tests check on every shape.
inline std::string to_string(const Expr& expr)
{
    return std::visit(
        Overloaded{
            [](const NumberExpr& node) { return formatNumber(node.value); },
            [](const VariableExpr& node) { return node.name; },
            [](const AssignExpr& node) { return node.name + " = " + to_string(*node.value); },
            [](const UnaryExpr& node) {
                const std::string inner = to_string(*node.operand);
                const bool parenthesize = expressionPrecedence(*node.operand) <= kUnaryPrec;
                const std::string operand = parenthesize ? "(" + inner + ")" : inner;
                return std::string(operatorSymbol(node.op)) + operand;
            },
            [](const BinaryExpr& node) {
                const int prec = precedence(node.op);

                std::string lhs = to_string(*node.lhs);
                if (expressionPrecedence(*node.lhs) < prec ||
                    (expressionPrecedence(*node.lhs) == prec && isRightAssociative(node.op)))
                {
                    lhs = "(" + lhs + ")";
                }

                std::string rhs = to_string(*node.rhs);
                if (expressionPrecedence(*node.rhs) < prec ||
                    (expressionPrecedence(*node.rhs) == prec && !isRightAssociative(node.op)))
                {
                    rhs = "(" + rhs + ")";
                }

                return lhs + " " + std::string(operatorSymbol(node.op)) + " " + rhs;
            },
            [](const CallExpr& node) {
                std::string text = node.callee + "(";
                for (std::size_t i = 0; i < node.args.size(); ++i)
                {
                    if (i > 0)
                    {
                        text += ", ";
                    }
                    text += to_string(*node.args[i]);
                }
                text += ")";
                return text;
            },
        },
        expr.node);
}

// ---------------------------------------------------------------------------
// Inspection helpers
// ---------------------------------------------------------------------------

inline void collectVariables(const Expr& expr, std::set<std::string>& names)
{
    std::visit(Overloaded{
                   [](const NumberExpr&) {},
                   [&](const VariableExpr& node) { names.insert(node.name); },
                   [&](const AssignExpr& node) {
                       names.insert(node.name);
                       collectVariables(*node.value, names);
                   },
                   [&](const UnaryExpr& node) { collectVariables(*node.operand, names); },
                   [&](const BinaryExpr& node) {
                       collectVariables(*node.lhs, names);
                       collectVariables(*node.rhs, names);
                   },
                   [&](const CallExpr& node) {
                       for (const ExprPtr& arg : node.args)
                       {
                           collectVariables(*arg, names);
                       }
                   },
               },
               expr.node);
}

// Sorted, de-duplicated list of the names an expression still depends on.
inline std::vector<std::string> variables(const Expr& expr)
{
    std::set<std::string> names;
    collectVariables(expr, names);
    return {names.begin(), names.end()};
}

// ---------------------------------------------------------------------------
// Constant folding
// ---------------------------------------------------------------------------

// A subtree without free variables can be replaced by its value. Mathematical
// constants count as names, so `2 * pi` is deliberately left unfolded: keeping
// the readable form is more useful than a 17 digit literal.
inline std::optional<double> constantValue(const Expr& expr)
{
    if (!variables(expr).empty())
    {
        return std::nullopt;
    }
    Environment scratch;
    auto value = eval(expr, scratch);
    if (!value)
    {
        return std::nullopt;
    }
    return *value;
}

// Rebuilds the tree bottom-up, replacing every constant subtree by a number.
// Nodes that fail to evaluate (1 / 0, sqrt(-1)) are kept as written.
inline ExprPtr fold(const Expr& expr)
{
    if (const auto* number = std::get_if<NumberExpr>(&expr.node))
    {
        return makeNode(*number);
    }
    if (const auto* variable = std::get_if<VariableExpr>(&expr.node))
    {
        return makeNode(*variable);
    }
    if (const auto* assign = std::get_if<AssignExpr>(&expr.node))
    {
        return makeNode(AssignExpr{assign->name, assign->pos, fold(*assign->value)});
    }
    if (const auto* unary = std::get_if<UnaryExpr>(&expr.node))
    {
        ExprPtr node = makeNode(UnaryExpr{unary->op, unary->pos, fold(*unary->operand)});
        if (const auto value = constantValue(*node))
        {
            return makeNode(NumberExpr{*value});
        }
        return node;
    }
    if (const auto* binary = std::get_if<BinaryExpr>(&expr.node))
    {
        ExprPtr node =
            makeNode(BinaryExpr{binary->op, binary->pos, fold(*binary->lhs), fold(*binary->rhs)});
        if (const auto value = constantValue(*node))
        {
            return makeNode(NumberExpr{*value});
        }
        return node;
    }

    const auto& call = std::get<CallExpr>(expr.node);
    std::vector<ExprPtr> args;
    args.reserve(call.args.size());
    for (const ExprPtr& arg : call.args)
    {
        args.push_back(fold(*arg));
    }
    ExprPtr node = makeNode(CallExpr{call.callee, call.pos, std::move(args)});
    if (const auto value = constantValue(*node))
    {
        return makeNode(NumberExpr{*value});
    }
    return node;
}

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------

inline std::expected<ExprPtr, EngineError> parse(std::string_view text)
{
    auto tokens = tokenize(text);
    if (!tokens)
    {
        return std::unexpected<EngineError>(std::move(tokens.error()));
    }
    return Parser::parse(*tokens);
}

inline std::expected<double, EngineError> evaluate(std::string_view text, Environment& env)
{
    auto expr = parse(text);
    if (!expr)
    {
        return std::unexpected<EngineError>(std::move(expr.error()));
    }
    return eval(**expr, env);
}

// Convenience overload for expressions that do not assign anything.
inline std::expected<double, EngineError> evaluate(std::string_view text)
{
    Environment env;
    return evaluate(text, env);
}

// Renders the offending line with a caret under the reported position, e.g.
//   2 + * 3
//       ^ [parse] Unexpected '*'
inline std::string formatError(std::string_view source, const EngineError& error)
{
    std::string text(source);
    text += '\n';
    text.append(error.pos, ' ');
    text += '^';
    text += ' ';
    text += error.kind == EngineError::Kind::Parse ? "[parse] " : "[eval] ";
    text += error.message;
    text += '\n';
    return text;
}

inline std::string_view trim(std::string_view text)
{
    const std::size_t first = text.find_first_not_of(" \t\r\n");
    if (first == std::string_view::npos)
    {
        return {};
    }
    const std::size_t last = text.find_last_not_of(" \t\r\n");
    return text.substr(first, last - first + 1);
}

// Line oriented read-eval-print loop over plain streams, which keeps it
// testable: a test can feed an istringstream and inspect an ostringstream
// instead of needing a terminal.
inline void runRepl(std::istream& in, std::ostream& out, Environment& env)
{
    std::string line;
    while (std::getline(in, line))
    {
        const std::string_view statement = trim(line);
        if (statement.empty())
        {
            continue;
        }
        if (statement == "quit" || statement == "exit")
        {
            break;
        }
        if (statement == "vars")
        {
            for (const std::string& name : env.names())
            {
                out << name << " = " << formatNumber(env.find(name).value_or(0.0)) << '\n';
            }
            continue;
        }

        auto value = evaluate(statement, env);
        if (!value)
        {
            out << formatError(statement, value.error());
            continue;
        }
        out << formatNumber(*value) << '\n';
    }
}

// ---------------------------------------------------------------------------
// Demo
// ---------------------------------------------------------------------------

inline void demoExpressionEngine()
{
    std::cout << "=== Expression Engine Demo (AST + variables + functions) ===\n\n";
    Environment env;

    std::cout << "--- evaluation ---\n";
    const std::string_view expressions[] = {
        "1 + 2 * 3",    "(1 + 2) * 3",         "2 ^ 3 ^ 2",     "-2^2",           "10 - 2 - 3",
        "7 % 3",        "sqrt(16) + 2^2",      "max(3, 7, 5)",  "clamp(42, 0, 10)", "hypot(3, 4)",
        "2 * pi",       "avg(1, 2, 3, 4)",
    };
    for (std::string_view text : expressions)
    {
        auto value = evaluate(text, env);
        if (!value)
        {
            std::cout << formatError(text, value.error());
            continue;
        }
        std::cout << text << " = " << formatNumber(*value) << '\n';
    }

    std::cout << "\n--- ast, free variables and constant folding ---\n";
    const std::string_view shapes[] = {"(2 + 3) * 4", "2 * x + sqrt(9)", "1 / 0"};
    for (std::string_view text : shapes)
    {
        auto expr = parse(text);
        if (!expr)
        {
            std::cout << formatError(text, expr.error());
            continue;
        }

        const std::vector<std::string> names = variables(**expr);
        std::cout << "source : " << text << '\n';
        std::cout << "ast    : " << to_string(**expr) << '\n';
        std::cout << "folded : " << to_string(*fold(**expr)) << '\n';
        std::cout << "free   : ";
        if (names.empty())
        {
            std::cout << "(none)";
        }
        for (std::size_t i = 0; i < names.size(); ++i)
        {
            std::cout << (i == 0 ? "" : ", ") << names[i];
        }
        std::cout << "\n\n";
    }

    std::cout << "--- every failure points at the offending column ---\n";
    const std::string_view broken[] = {
        "2 + * 3", "x * 2", "1 / 0", "sqrt(-1)", "nope(1)", "sqrt(1, 2)", "pi = 3",
    };
    for (std::string_view text : broken)
    {
        auto value = evaluate(text, env);
        if (value)
        {
            std::cout << text << " = " << formatNumber(*value) << '\n';
            continue;
        }
        std::cout << formatError(text, value.error());
    }

    std::cout << "\n--- scripted repl session ---\n";
    std::istringstream session("x = 2 + 3\nx * 2\ny = x ^ 2\nvars\n1 / 0\nquit\n");
    runRepl(session, std::cout, env);
}

} // namespace adi_expr::engine
