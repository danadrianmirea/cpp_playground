// CppUTest (with memory leak detection enabled) defines `new` as
// new(__FILE__, __LINE__). That macro breaks the placement-new expressions
// inside the libstdc++ templates this engine instantiates (std::function,
// unordered_map, ...), so the header has to be parsed before CppUTest is
// pulled in. Keep this include order.
#include "expressionEvaluator.hpp"
#include "expressionEngine.hpp"

#include "CppUTest/CommandLineTestRunner.h"
#include "CppUTest/TestHarness.h"

#include <sstream>
#include <string>
#include <string_view>

namespace engine = adi_expr::engine;

namespace {

// Helpers keep the assertions readable: every one of them fails the test with
// the engine's own message when the operation under test does not succeed.

std::string astOf(std::string_view source)
{
    auto expr = engine::parse(source);
    if (!expr)
    {
        const std::string message =
            "parse failed for '" + std::string(source) + "': " + expr.error().message;
        FAIL(message.c_str());
        return {};
    }
    return engine::to_string(**expr);
}

std::string foldedOf(std::string_view source)
{
    auto expr = engine::parse(source);
    if (!expr)
    {
        const std::string message =
            "parse failed for '" + std::string(source) + "': " + expr.error().message;
        FAIL(message.c_str());
        return {};
    }
    return engine::to_string(*engine::fold(**expr));
}

double valueOf(std::string_view source, engine::Environment& env)
{
    auto value = engine::evaluate(source, env);
    if (!value)
    {
        const std::string message =
            "evaluation failed for '" + std::string(source) + "': " + value.error().message;
        FAIL(message.c_str());
        return 0.0;
    }
    return *value;
}

engine::EngineError errorOf(std::string_view source, engine::Environment& env)
{
    auto value = engine::evaluate(source, env);
    if (value)
    {
        const std::string message = "expected an error for '" + std::string(source) + "'";
        FAIL(message.c_str());
        return {};
    }
    return value.error();
}

} // namespace

TEST_GROUP(EngineTokenizer)
{
};

TEST(EngineTokenizer, SplitsIdentifiersNumbersAndOperators)
{
    auto tokens = engine::tokenize("ab + 1.5e2");
    CHECK_TRUE(tokens.has_value());
    CHECK_EQUAL(std::size_t{4}, tokens->size());

    CHECK_TRUE((*tokens)[0].type == engine::TokenType::Identifier);
    STRCMP_EQUAL("ab", std::string((*tokens)[0].text).c_str());
    DOUBLES_EQUAL(150.0, (*tokens)[2].value, 0.0001);
    CHECK_TRUE((*tokens)[3].type == engine::TokenType::End);
}

TEST(EngineTokenizer, RecordsTokenPositions)
{
    auto tokens = engine::tokenize("  12 + 3");
    CHECK_TRUE(tokens.has_value());
    CHECK_EQUAL(std::size_t{2}, (*tokens)[0].pos);
    CHECK_EQUAL(std::size_t{5}, (*tokens)[1].pos);
}

TEST(EngineTokenizer, AcceptsDecimalWithoutLeadingDigit)
{
    auto tokens = engine::tokenize(".5");
    CHECK_TRUE(tokens.has_value());
    DOUBLES_EQUAL(0.5, (*tokens)[0].value, 0.0001);
}

TEST(EngineTokenizer, RejectsUnknownCharacter)
{
    auto tokens = engine::tokenize("1 $ 2");
    CHECK_FALSE(tokens.has_value());
    CHECK_TRUE(tokens.error().kind == engine::EngineError::Kind::Parse);
    CHECK_EQUAL(std::size_t{2}, tokens.error().pos);
}

TEST_GROUP(EnginePrinter)
{
};

TEST(EnginePrinter, InsertsOnlyTheParenthesesThatAreNeeded)
{
    STRCMP_EQUAL("1 + 2 * 3", astOf("1+2*3").c_str());
    STRCMP_EQUAL("(1 + 2) * 3", astOf("(1+2)*3").c_str());
    STRCMP_EQUAL("2 ^ 3 ^ 2", astOf("2^3^2").c_str());
    STRCMP_EQUAL("(2 ^ 3) ^ 2", astOf("(2^3)^2").c_str());
    STRCMP_EQUAL("10 - 2 - 3", astOf("10-2-3").c_str());
}

TEST(EnginePrinter, ParenthesisesLeftAssociativeRightOperands)
{
    STRCMP_EQUAL("10 - (2 - 3)", astOf("10-(2-3)").c_str());
    STRCMP_EQUAL("20 / (2 / 5)", astOf("20/(2/5)").c_str());
}

TEST(EnginePrinter, PrintsUnaryOperators)
{
    STRCMP_EQUAL("-2 ^ 2", astOf("-2^2").c_str());
    STRCMP_EQUAL("-(2 + 3)", astOf("-(2+3)").c_str());
    STRCMP_EQUAL("-(-5)", astOf("-(-5)").c_str());
}

TEST(EnginePrinter, PrintsCallsAndAssignments)
{
    STRCMP_EQUAL("max(3, 7, 5)", astOf("max(3,7,5)").c_str());
    STRCMP_EQUAL("sqrt(x) + 1", astOf("sqrt(x)+1").c_str());
    STRCMP_EQUAL("x = 2 + 3", astOf("x = 2+3").c_str());
}

TEST(EnginePrinter, FormatsNumbersWithTheShortestRepresentation)
{
    STRCMP_EQUAL("42", astOf("42").c_str());
    STRCMP_EQUAL("1.5", astOf("1.5").c_str());
    STRCMP_EQUAL("0.5", astOf(".5").c_str());
}

TEST(EnginePrinter, ReparsesToTheSameText)
{
    const std::string_view sources[] = {"1+2*3", "(1+2)*3", "2^3^2", "-2^2", "sqrt(2)*3+1",
                                        "max(1,2,3)", "10-(2-3)", "2*-3", "x = 2 ^ 2 * 3"};
    for (std::string_view source : sources)
    {
        const std::string once = astOf(source);
        const std::string twice = astOf(once);
        STRCMP_EQUAL(once.c_str(), twice.c_str());
    }
}

TEST_GROUP(EngineEvaluation)
{
    engine::Environment env;
};

// The second engine must not change the meaning of anything the first one
// already understood, hence the direct comparison against adi_expr::evaluate.
TEST(EngineEvaluation, AgreesWithTheFirstEngine)
{
    const std::string_view sources[] = {"1+2*3",  "(1+2)*3", "2^3^2",   "-2^2",
                                        "10-2-3", "20/2/5",  "7%3",     "16^0.5",
                                        "3*-2",   "-(2+3)",  "7.5%2",   "3.5*2+1"};
    for (std::string_view source : sources)
    {
        DOUBLES_EQUAL(adi_expr::evaluate(source), valueOf(source, env), 0.0001);
    }
}

TEST(EngineEvaluation, IgnoresWhitespace)
{
    DOUBLES_EQUAL(3.0, valueOf("  1 +  2 ", env), 0.0001);
}

TEST(EngineEvaluation, AppliesVariadicAndFixedArityFunctions)
{
    DOUBLES_EQUAL(7.0, valueOf("max(3, 7, 5)", env), 0.0001);
    DOUBLES_EQUAL(3.0, valueOf("min(3, 7, 5)", env), 0.0001);
    DOUBLES_EQUAL(2.5, valueOf("avg(1, 2, 3, 4)", env), 0.0001);
    DOUBLES_EQUAL(1024.0, valueOf("pow(2, 10)", env), 0.0001);
    DOUBLES_EQUAL(5.0, valueOf("hypot(3, 4)", env), 0.0001);
    DOUBLES_EQUAL(10.0, valueOf("clamp(42, 0, 10)", env), 0.0001);
}

TEST(EngineEvaluation, NestsCalls)
{
    DOUBLES_EQUAL(4.0, valueOf("sqrt(max(9, 16))", env), 0.0001);
    DOUBLES_EQUAL(2.0, valueOf("log(exp(2))", env), 0.0001);
}

TEST(EngineEvaluation, ReportsDivisionAndModulusByZero)
{
    const auto division = errorOf("1 / 0", env);
    CHECK_TRUE(division.kind == engine::EngineError::Kind::Evaluate);
    STRCMP_CONTAINS("Division by zero", division.message.c_str());
    CHECK_EQUAL(std::size_t{2}, division.pos);

    STRCMP_CONTAINS("Modulus by zero", errorOf("5 % 0", env).message.c_str());
}

TEST_GROUP(EngineVariables)
{
    engine::Environment env;
};

TEST(EngineVariables, SeedsMathematicalConstants)
{
    DOUBLES_EQUAL(3.14159265358979, valueOf("pi", env), 0.0001);
    DOUBLES_EQUAL(2.71828182845905, valueOf("e", env), 0.0001);
    DOUBLES_EQUAL(6.28318530717959, valueOf("tau", env), 0.0001);
}

TEST(EngineVariables, AssignmentStoresAndReturnsTheValue)
{
    DOUBLES_EQUAL(5.0, valueOf("x = 2 + 3", env), 0.0001);
    CHECK_TRUE(env.find("x").has_value());
    DOUBLES_EQUAL(5.0, env.find("x").value_or(0.0), 0.0001);
    DOUBLES_EQUAL(10.0, valueOf("x * 2", env), 0.0001);
}

TEST(EngineVariables, AssignmentMayReuseTheSameName)
{
    (void)valueOf("x = 1", env);
    DOUBLES_EQUAL(2.0, valueOf("x = x + 1", env), 0.0001);
    DOUBLES_EQUAL(2.0, env.find("x").value_or(0.0), 0.0001);
}

TEST(EngineVariables, UndefinedVariableReportsItsPosition)
{
    const auto error = errorOf("2 * zzz", env);
    CHECK_TRUE(error.kind == engine::EngineError::Kind::Evaluate);
    CHECK_EQUAL(std::size_t{4}, error.pos);
    STRCMP_CONTAINS("zzz", error.message.c_str());
}

TEST(EngineVariables, ConstantsAreReadOnly)
{
    const auto error = errorOf("pi = 3", env);
    CHECK_TRUE(error.kind == engine::EngineError::Kind::Evaluate);
    STRCMP_CONTAINS("constant", error.message.c_str());
    DOUBLES_EQUAL(3.14159265358979, valueOf("pi", env), 0.0001);
}

TEST(EngineVariables, NamesAreListedSorted)
{
    (void)valueOf("zeta = 1", env);
    (void)valueOf("alpha = 2", env);
    const std::vector<std::string> names = env.names();

    CHECK_TRUE(std::is_sorted(names.begin(), names.end()));
    CHECK_TRUE(std::find(names.begin(), names.end(), "alpha") != names.end());
    CHECK_TRUE(std::find(names.begin(), names.end(), "zeta") != names.end());
}

TEST_GROUP(EngineFunctions)
{
    engine::Environment env;
};

TEST(EngineFunctions, SingleArgumentFunctions)
{
    DOUBLES_EQUAL(4.0, valueOf("sqrt(16)", env), 0.0001);
    DOUBLES_EQUAL(3.0, valueOf("cbrt(27)", env), 0.0001);
    DOUBLES_EQUAL(3.5, valueOf("abs(-3.5)", env), 0.0001);
    DOUBLES_EQUAL(3.0, valueOf("ceil(2.1)", env), 0.0001);
    DOUBLES_EQUAL(2.0, valueOf("floor(2.9)", env), 0.0001);
}

TEST(EngineFunctions, UnknownFunctionIsAnEvaluationError)
{
    const auto error = errorOf("nope(1)", env);
    CHECK_TRUE(error.kind == engine::EngineError::Kind::Evaluate);
    CHECK_EQUAL(std::size_t{0}, error.pos);
    STRCMP_CONTAINS("nope", error.message.c_str());
}

TEST(EngineFunctions, ReportsArityMismatch)
{
    STRCMP_CONTAINS("expects 1 argument", errorOf("sqrt(1, 2)", env).message.c_str());
    STRCMP_CONTAINS("3 arguments", errorOf("clamp(1, 2)", env).message.c_str());
}

TEST(EngineFunctions, ReportsDomainErrors)
{
    STRCMP_CONTAINS("negative", errorOf("sqrt(-1)", env).message.c_str());
    STRCMP_CONTAINS("non-positive", errorOf("log(0)", env).message.c_str());
    STRCMP_CONTAINS("low > high", errorOf("clamp(1, 10, 0)", env).message.c_str());
}

TEST_GROUP(EngineParseErrors)
{
};

TEST(EngineParseErrors, EmptyInputIsRejected)
{
    auto expr = engine::parse("   ");
    CHECK_FALSE(expr.has_value());
    CHECK_TRUE(expr.error().kind == engine::EngineError::Kind::Parse);
}

TEST(EngineParseErrors, UnbalancedParentheses)
{
    CHECK_FALSE(engine::parse("(1+2").has_value());
    CHECK_FALSE(engine::parse("1+2)").has_value());
}

TEST(EngineParseErrors, ConsecutiveOperatorsPointAtTheOperator)
{
    auto expr = engine::parse("2 + * 3");
    CHECK_FALSE(expr.has_value());
    CHECK_EQUAL(std::size_t{4}, expr.error().pos);
}

TEST(EngineParseErrors, MalformedNumbersAreRejected)
{
    CHECK_FALSE(engine::parse("1..2").has_value());
}

TEST(EngineParseErrors, UnclosedFunctionCallNamesTheFunction)
{
    auto expr = engine::parse("max(1, 2");
    CHECK_FALSE(expr.has_value());
    STRCMP_CONTAINS("max", expr.error().message.c_str());
}

TEST_GROUP(EngineFolding)
{
};

TEST(EngineFolding, ReplacesConstantSubtreesWithTheirValue)
{
    STRCMP_EQUAL("20", foldedOf("(2 + 3) * 4").c_str());
    STRCMP_EQUAL("6", foldedOf("sqrt(9) * 2").c_str());
}

TEST(EngineFolding, KeepsVariablePartsIntact)
{
    STRCMP_EQUAL("2 * x + 3", foldedOf("2 * x + sqrt(9)").c_str());
}

TEST(EngineFolding, KeepsMathematicalConstantsReadable)
{
    STRCMP_EQUAL("2 * pi", foldedOf("2 * pi").c_str());
}

TEST(EngineFolding, KeepsExpressionsThatFailToEvaluate)
{
    STRCMP_EQUAL("1 / 0", foldedOf("1 / 0").c_str());
    STRCMP_EQUAL("sqrt(-1)", foldedOf("sqrt(-1)").c_str());
}

TEST_GROUP(EngineVariableCollection)
{
};

TEST(EngineVariableCollection, ListsNamesSortedAndDeduplicated)
{
    auto expr = engine::parse("b + a * b + pi");
    CHECK_TRUE(expr.has_value());

    const std::vector<std::string> names = engine::variables(**expr);
    CHECK_EQUAL(std::size_t{3}, names.size());
    STRCMP_EQUAL("a", names[0].c_str());
    STRCMP_EQUAL("b", names[1].c_str());
    STRCMP_EQUAL("pi", names[2].c_str());
}

TEST(EngineVariableCollection, IsEmptyForPureArithmetic)
{
    auto expr = engine::parse("1 + 2 * 3");
    CHECK_TRUE(expr.has_value());
    CHECK_TRUE(engine::variables(**expr).empty());
}

TEST_GROUP(EngineErrorFormatter)
{
};

TEST(EngineErrorFormatter, PutsTheCaretUnderTheOffendingColumn)
{
    const auto value = engine::evaluate("2 + * 3");
    CHECK_FALSE(value.has_value());
    STRCMP_EQUAL("2 + * 3\n    ^ [parse] Unexpected '*'\n",
                 engine::formatError("2 + * 3", value.error()).c_str());
}

TEST(EngineErrorFormatter, TagsEvaluationErrors)
{
    const auto value = engine::evaluate("1 / 0");
    CHECK_FALSE(value.has_value());
    STRCMP_CONTAINS("[eval]", engine::formatError("1 / 0", value.error()).c_str());
}

TEST_GROUP(EngineRepl)
{
    engine::Environment env;
};

TEST(EngineRepl, EvaluatesOneStatementPerLine)
{
    std::istringstream input("x = 6\nx * 7\nquit\n9 * 9\n");
    std::ostringstream output;
    engine::runRepl(input, output, env);

    const std::string text = output.str();
    STRCMP_CONTAINS("42", text.c_str());
    CHECK_TRUE(text.find("81") == std::string::npos); // stops at "quit"
    DOUBLES_EQUAL(6.0, env.find("x").value_or(0.0), 0.0001);
}

TEST(EngineRepl, PrintsErrorsWithACaret)
{
    std::istringstream input("1 / 0\nquit\n");
    std::ostringstream output;
    engine::runRepl(input, output, env);

    STRCMP_CONTAINS("Division by zero", output.str().c_str());
    STRCMP_CONTAINS("^", output.str().c_str());
}

TEST(EngineRepl, ListsBindingsWithTheVarsCommand)
{
    std::istringstream input("vars\nquit\n");
    std::ostringstream output;
    engine::runRepl(input, output, env);
    STRCMP_CONTAINS("pi", output.str().c_str());
}

TEST(EngineRepl, SkipsBlankLines)
{
    std::istringstream input("\n   \n2 + 2\nquit\n");
    std::ostringstream output;
    engine::runRepl(input, output, env);
    STRCMP_EQUAL("4\n", output.str().c_str());
}

