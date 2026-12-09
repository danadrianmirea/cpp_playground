#pragma once

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "calculator.hpp"

namespace adi_expr {

enum class TokenType {
    Number,
    Plus,
    Minus,
    Star,
    Slash,
    Percent,
    Caret,
    LParen,
    RParen,
    End
};

struct Token {
    TokenType type;
    double value;
    std::size_t pos;
};

// Turns an expression string into a flat token stream. The final token is
// always TokenType::End so the parser never has to bounds-check.
class Lexer {
public:
    std::vector<Token> tokenize(std::string_view input) const {
        std::vector<Token> tokens;
        std::size_t i = 0;
        const std::size_t n = input.size();

        while (i < n) {
            const unsigned char c = static_cast<unsigned char>(input[i]);
            if (std::isspace(c)) {
                ++i;
                continue;
            }
            if (std::isdigit(c) || c == '.') {
                tokens.push_back(scanNumber(input, i));
                continue;
            }

            TokenType type;
            switch (c) {
                case '+': type = TokenType::Plus; break;
                case '-': type = TokenType::Minus; break;
                case '*': type = TokenType::Star; break;
                case '/': type = TokenType::Slash; break;
                case '%': type = TokenType::Percent; break;
                case '^': type = TokenType::Caret; break;
                case '(': type = TokenType::LParen; break;
                case ')': type = TokenType::RParen; break;
                default:
                    throw std::invalid_argument(
                        "Unexpected character '" + std::string(1, static_cast<char>(c)) +
                        "' at position " + std::to_string(i));
            }
            tokens.push_back(Token{type, 0.0, i});
            ++i;
        }

        tokens.push_back(Token{TokenType::End, 0.0, n});
        return tokens;
    }

private:
    static Token scanNumber(std::string_view input, std::size_t& i) {
        const std::size_t start = i;
        const std::size_t n = input.size();
        bool seenDigit = false;
        bool seenDot = false;

        while (i < n) {
            const char c = input[i];
            if (std::isdigit(static_cast<unsigned char>(c))) {
                seenDigit = true;
                ++i;
            } else if (c == '.' && !seenDot) {
                seenDot = true;
                ++i;
            } else {
                break;
            }
        }

        if (!seenDigit) {
            throw std::invalid_argument("Invalid number at position " + std::to_string(start));
        }

        const double value = std::stod(std::string(input.substr(start, i - start)));
        return Token{TokenType::Number, value, start};
    }
};

// Pratt / precedence-climbing parser that evaluates as it parses (no AST).
// Each binary operator has a binding power; a left-associative operator
// recurses with prec + 1 so equal-precedence operators stay left-grouped,
// while a right-associative operator recurses with prec so they nest right.
class Parser {
public:
    explicit Parser(const std::vector<Token>& tokens) : tokens_(tokens) {}

    double parse() {
        const double result = parseExpr(0);
        if (peek().type != TokenType::End) {
            throw std::invalid_argument(
                "Unexpected token at position " + std::to_string(peek().pos));
        }
        return result;
    }

private:
    // Higher than '*'(20) but lower than '^'(30): -2^2 == -(2^2).
    static constexpr int kUnaryPrec = 25;

    struct OpInfo {
        TokenType type;
        int prec;
        bool rightAssoc;
    };
    static constexpr OpInfo kBinaryOps[] = {
        {TokenType::Caret, 30, true},
        {TokenType::Star, 20, false},
        {TokenType::Slash, 20, false},
        {TokenType::Percent, 20, false},
        {TokenType::Plus, 10, false},
        {TokenType::Minus, 10, false},
    };

    const Token& peek() const { return tokens_[index_]; }
    const Token& advance() { return tokens_[index_++]; }

    static const OpInfo* binaryOp(TokenType type) {
        for (const auto& op : kBinaryOps) {
            if (op.type == type) {
                return &op;
            }
        }
        return nullptr;
    }

    double parseExpr(int minBp) {
        double lhs = parsePrefix();
        for (;;) {
            const OpInfo* op = binaryOp(peek().type);
            if (op == nullptr || op->prec < minBp) {
                break;
            }
            const TokenType type = advance().type;
            const int nextMin = op->prec + (op->rightAssoc ? 0 : 1);
            const double rhs = parseExpr(nextMin);
            lhs = applyBinary(type, lhs, rhs);
        }
        return lhs;
    }

    double parsePrefix() {
        const Token tok = advance();
        switch (tok.type) {
            case TokenType::Number:
                return tok.value;
            case TokenType::Minus:
                return calculator::negate(parseExpr(kUnaryPrec));
            case TokenType::Plus:
                return parseExpr(kUnaryPrec);
            case TokenType::LParen: {
                const double value = parseExpr(0);
                if (peek().type != TokenType::RParen) {
                    throw std::invalid_argument(
                        "Expected ')' at position " + std::to_string(peek().pos));
                }
                advance();
                return value;
            }
            default:
                throw std::invalid_argument(
                    "Unexpected token at position " + std::to_string(tok.pos));
        }
    }

    static double applyBinary(TokenType op, double a, double b) {
        switch (op) {
            case TokenType::Plus: return calculator::add(a, b);
            case TokenType::Minus: return calculator::subtract(a, b);
            case TokenType::Star: return calculator::multiply(a, b);
            case TokenType::Slash: return calculator::divide(a, b);
            case TokenType::Percent: return calculator::modulus(a, b);
            case TokenType::Caret: return calculator::power(a, b);
            default: throw std::invalid_argument("Unknown operator");
        }
    }

    const std::vector<Token>& tokens_;
    std::size_t index_ = 0;
};

inline double evaluate(std::string_view expr) {
    const Lexer lexer;
    const std::vector<Token> tokens = lexer.tokenize(expr);
    Parser parser(tokens);
    return parser.parse();
}

inline void demoExpressionEvaluator() {
    const std::string_view expressions[] = {
        "1 + 2 * 3",
        "(1 + 2) * 3",
        "2 ^ 3 ^ 2",
        "-2 ^ 2",
        "10 - 2 - 3",
        "7 % 3",
        "16 ^ 0.5",
        "3.5 * 2 + 1",
    };

    std::cout << "=== Expression Evaluator Demo ===\n";
    for (auto expr : expressions) {
        std::cout << expr << " = " << evaluate(expr) << "\n";
    }

    std::cout << "\n--- error handling ---\n";
    for (auto expr : {std::string_view{"1 / 0"}, std::string_view{"2 + * 3"}}) {
        try {
            std::cout << expr << " = " << evaluate(expr) << "\n";
        } catch (const std::invalid_argument& e) {
            std::cout << expr << " -> error: " << e.what() << "\n";
        }
    }
}

} // namespace adi_expr
