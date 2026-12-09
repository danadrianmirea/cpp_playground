#include "CppUTest/TestHarness.h"
#include "CppUTest/CommandLineTestRunner.h"
#include "expressionEvaluator.hpp"

TEST_GROUP(ExpressionLiterals)
{
};

TEST(ExpressionLiterals, Integer)
{
    DOUBLES_EQUAL(42.0, adi_expr::evaluate("42"), 0.0001);
}

TEST(ExpressionLiterals, Decimal)
{
    DOUBLES_EQUAL(3.14, adi_expr::evaluate("3.14"), 0.0001);
}

TEST_GROUP(ExpressionPrecedence)
{
};

TEST(ExpressionPrecedence, MultiplyBeforeAdd)
{
    DOUBLES_EQUAL(7.0, adi_expr::evaluate("1+2*3"), 0.0001);
    DOUBLES_EQUAL(10.0, adi_expr::evaluate("2*3+4"), 0.0001);
}

TEST_GROUP(ExpressionAssociativity)
{
};

TEST(ExpressionAssociativity, LeftAssociativeSubtraction)
{
    DOUBLES_EQUAL(5.0, adi_expr::evaluate("10-2-3"), 0.0001);
}

TEST(ExpressionAssociativity, LeftAssociativeDivision)
{
    DOUBLES_EQUAL(2.0, adi_expr::evaluate("20/2/5"), 0.0001);
}

TEST(ExpressionAssociativity, RightAssociativePower)
{
    DOUBLES_EQUAL(512.0, adi_expr::evaluate("2^3^2"), 0.0001);
}

TEST_GROUP(ExpressionParentheses)
{
};

TEST(ExpressionParentheses, OverridesPrecedence)
{
    DOUBLES_EQUAL(9.0, adi_expr::evaluate("(1+2)*3"), 0.0001);
}

TEST(ExpressionParentheses, Nested)
{
    DOUBLES_EQUAL(2.0, adi_expr::evaluate("((2))"), 0.0001);
}

TEST_GROUP(ExpressionUnary)
{
};

TEST(ExpressionUnary, BindsBelowPower)
{
    DOUBLES_EQUAL(-4.0, adi_expr::evaluate("-2^2"), 0.0001);
}

TEST(ExpressionUnary, AfterOperator)
{
    DOUBLES_EQUAL(-6.0, adi_expr::evaluate("3*-2"), 0.0001);
}

TEST(ExpressionUnary, BeforeGroup)
{
    DOUBLES_EQUAL(-5.0, adi_expr::evaluate("-(2+3)"), 0.0001);
}

TEST(ExpressionUnary, UnaryPlusIsIdentity)
{
    DOUBLES_EQUAL(5.0, adi_expr::evaluate("+5"), 0.0001);
}

TEST_GROUP(ExpressionModuloDecimal)
{
};

TEST(ExpressionModuloDecimal, ModuloIntegers)
{
    DOUBLES_EQUAL(1.0, adi_expr::evaluate("7%3"), 0.0001);
}

TEST(ExpressionModuloDecimal, ModuloDoubles)
{
    DOUBLES_EQUAL(1.5, adi_expr::evaluate("7.5%2"), 0.0001);
}

TEST(ExpressionModuloDecimal, DecimalExponent)
{
    DOUBLES_EQUAL(4.0, adi_expr::evaluate("16^0.5"), 0.0001);
}

TEST_GROUP(ExpressionWhitespace)
{
};

TEST(ExpressionWhitespace, Ignored)
{
    DOUBLES_EQUAL(3.0, adi_expr::evaluate("  1 +  2 "), 0.0001);
}

TEST_GROUP(ExpressionErrors)
{
};

TEST(ExpressionErrors, DivisionByZero)
{
    auto lambda = [] { (void)adi_expr::evaluate("1/0"); };
    CHECK_THROWS(std::invalid_argument, lambda());
}

TEST(ExpressionErrors, ModuloByZero)
{
    auto lambda = [] { (void)adi_expr::evaluate("1%0"); };
    CHECK_THROWS(std::invalid_argument, lambda());
}

TEST(ExpressionErrors, EmptyExpression)
{
    auto lambda = [] { (void)adi_expr::evaluate(""); };
    CHECK_THROWS(std::invalid_argument, lambda());
}

TEST(ExpressionErrors, OnlyWhitespace)
{
    auto lambda = [] { (void)adi_expr::evaluate("   "); };
    CHECK_THROWS(std::invalid_argument, lambda());
}

TEST(ExpressionErrors, MissingClosingParen)
{
    auto lambda = [] { (void)adi_expr::evaluate("(1+2"); };
    CHECK_THROWS(std::invalid_argument, lambda());
}

TEST(ExpressionErrors, ExtraClosingParen)
{
    auto lambda = [] { (void)adi_expr::evaluate("1+2)"); };
    CHECK_THROWS(std::invalid_argument, lambda());
}

TEST(ExpressionErrors, ConsecutiveOperators)
{
    auto lambda = [] { (void)adi_expr::evaluate("2+*3"); };
    CHECK_THROWS(std::invalid_argument, lambda());
}

TEST(ExpressionErrors, MalformedNumber)
{
    auto lambda = [] { (void)adi_expr::evaluate("1..2"); };
    CHECK_THROWS(std::invalid_argument, lambda());
}

TEST(ExpressionErrors, UnknownCharacter)
{
    auto lambda = [] { (void)adi_expr::evaluate("abc"); };
    CHECK_THROWS(std::invalid_argument, lambda());
}
