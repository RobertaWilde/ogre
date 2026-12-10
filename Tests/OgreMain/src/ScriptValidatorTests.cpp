/*
-----------------------------------------------------------------------------
This source file is part of OGRE
    (Object-oriented Graphics Rendering Engine)
For the latest info, see http://www.ogre3d.org/

Copyright (c) 2000-2014 Torus Knot Software Ltd

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS
FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR
COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER
IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
-----------------------------------------------------------------------------
*/

#include <gtest/gtest.h>

#include "OgreLogManager.h"
#include "OgreScriptValidator.h"

#include <atomic>
#include <thread>
#include <vector>

using namespace Ogre;

namespace
{
    class ScriptValidatorTest : public ::testing::Test
    {
    protected:
        // The validator itself needs no engine, but some Ogre string helpers
        // touch the log; install a quiet, non-file-backed manager.
        LogManager logMgr;

        ScriptValidatorTest()
        {
            logMgr.createLog("ScriptValidatorTests.log", true, false);
            logMgr.setMinLogLevel(LML_CRITICAL);
        }

        static bool hasCode(const ScriptValidationResult& result, ScriptValidationDiagnostic::Code code)
        {
            for(const ScriptValidationDiagnostic& d : result.getDiagnostics())
            {
                if(d.code == code)
                    return true;
            }
            return false;
        }

        static const ScriptValidationDiagnostic* findCode(const ScriptValidationResult& result,
                                                           ScriptValidationDiagnostic::Code code)
        {
            for(const ScriptValidationDiagnostic& d : result.getDiagnostics())
            {
                if(d.code == code)
                    return &d;
            }
            return nullptr;
        }
    };

    TEST_F(ScriptValidatorTest, AcceptsValidScriptAndReturnsCst)
    {
        const String script =
            "abstract material Base\n{\n  technique { pass { ambient 1 0 0 1 } }\n}\n"
            "material Concrete : Base\n{\n  technique { pass { diffuse 0 1 0 1 } }\n}\n";

        ScriptValidationResult result = ScriptValidator::validate(script, "valid.material");

        EXPECT_TRUE(result.ok());
        EXPECT_TRUE(result.getDiagnostics().empty());
        ASSERT_TRUE(result.getNodes());
        EXPECT_FALSE(result.getNodes()->empty());
    }

    TEST_F(ScriptValidatorTest, LocatesMissingName)
    {
        ScriptValidationResult result =
            ScriptValidator::validate("material\n{\n  technique { }\n}\n", "noname.material");

        ASSERT_FALSE(result.ok());
        const ScriptValidationDiagnostic* d =
            findCode(result, ScriptValidationDiagnostic::MISSING_OBJECT_NAME);
        ASSERT_NE(d, nullptr);
        EXPECT_EQ(d->line, 1u);
        EXPECT_FALSE(result.getNodes());
    }

    TEST_F(ScriptValidatorTest, LocatesDanglingColonAsMissingField)
    {
        ScriptValidationResult result =
            ScriptValidator::validate("material A :\n{\n}\n", "colon.material");

        ASSERT_FALSE(result.ok());
        const ScriptValidationDiagnostic* d =
            findCode(result, ScriptValidationDiagnostic::MISSING_FIELD);
        ASSERT_NE(d, nullptr);
        EXPECT_EQ(d->line, 1u);
    }

    TEST_F(ScriptValidatorTest, LocatesMissingClosingBrace)
    {
        ScriptValidationResult result =
            ScriptValidator::validate("material A\n{\n  technique { }\n", "missing.material");

        ASSERT_FALSE(result.ok());
        const ScriptValidationDiagnostic* d =
            findCode(result, ScriptValidationDiagnostic::MISMATCHED_BRACE);
        ASSERT_NE(d, nullptr);
        EXPECT_EQ(d->line, 2u);
    }

    TEST_F(ScriptValidatorTest, LocatesExtraClosingBrace)
    {
        ScriptValidationResult result =
            ScriptValidator::validate("material A { }\n}\n", "extra.material");

        ASSERT_FALSE(result.ok());
        const ScriptValidationDiagnostic* d =
            findCode(result, ScriptValidationDiagnostic::MISMATCHED_BRACE);
        ASSERT_NE(d, nullptr);
        EXPECT_EQ(d->line, 2u);
        // One precise diagnostic, not duplicated across the lexer layers.
        EXPECT_EQ(result.getDiagnostics().size(), 1u);
    }

    TEST_F(ScriptValidatorTest, LocatesUnterminatedQuote)
    {
        ScriptValidationResult result =
            ScriptValidator::validate("material \"A { }\n", "quote.material");

        ASSERT_FALSE(result.ok());
        const ScriptValidationDiagnostic* d =
            findCode(result, ScriptValidationDiagnostic::UNTERMINATED_CONSTRUCT);
        ASSERT_NE(d, nullptr);
        EXPECT_EQ(d->line, 1u);
    }

    TEST_F(ScriptValidatorTest, DetectsTwoNodeInheritanceCycle)
    {
        ScriptValidationResult result =
            ScriptValidator::validate("material A : B { }\nmaterial B : A { }\n", "cycle.material");

        ASSERT_FALSE(result.ok());
        EXPECT_TRUE(hasCode(result, ScriptValidationDiagnostic::CIRCULAR_INHERITANCE));
    }

    TEST_F(ScriptValidatorTest, DetectsSelfInheritance)
    {
        ScriptValidationResult result =
            ScriptValidator::validate("material A : A { }\n", "self.material");

        ASSERT_FALSE(result.ok());
        EXPECT_TRUE(hasCode(result, ScriptValidationDiagnostic::CIRCULAR_INHERITANCE));
    }

    TEST_F(ScriptValidatorTest, DetectsThreeNodeInheritanceCycle)
    {
        ScriptValidationResult result =
            ScriptValidator::validate("material A : C { }\nmaterial B : A { }\nmaterial C : B { }\n",
                                      "cycle3.material");

        ASSERT_FALSE(result.ok());
        EXPECT_TRUE(hasCode(result, ScriptValidationDiagnostic::CIRCULAR_INHERITANCE));
    }

    TEST_F(ScriptValidatorTest, DetectsUnknownBaseWithLocation)
    {
        ScriptValidationResult result =
            ScriptValidator::validate("material A : Ghost { }\n", "ghost.material");

        ASSERT_FALSE(result.ok());
        const ScriptValidationDiagnostic* d =
            findCode(result, ScriptValidationDiagnostic::UNKNOWN_BASE);
        ASSERT_NE(d, nullptr);
        EXPECT_EQ(d->line, 1u);
    }

    TEST_F(ScriptValidatorTest, AcceptsNestedInheritanceFromAbstractBase)
    {
        const String script =
            "abstract pass ParentPass { diffuse 1 0 0 1 }\n"
            "material Test { technique { pass : ParentPass { } } }\n";

        ScriptValidationResult result = ScriptValidator::validate(script, "nested.material");

        EXPECT_TRUE(result.ok());
    }

    TEST_F(ScriptValidatorTest, DetectsUnknownNestedBaseWithLocation)
    {
        const String script =
            "material Test\n{\n  technique\n  {\n    pass : GhostPass { }\n  }\n}\n";

        ScriptValidationResult result = ScriptValidator::validate(script, "nested.material");

        ASSERT_FALSE(result.ok());
        const ScriptValidationDiagnostic* d =
            findCode(result, ScriptValidationDiagnostic::UNKNOWN_BASE);
        ASSERT_NE(d, nullptr);
        EXPECT_EQ(d->line, 5u);
    }

    TEST_F(ScriptValidatorTest, AcceptsLongInheritanceChainWithoutCycle)
    {
        const String script =
            "abstract material A { }\n"
            "material B : A { }\n"
            "material C : B { }\n";

        ScriptValidationResult result = ScriptValidator::validate(script, "chain.material");

        EXPECT_TRUE(result.ok());
    }

    TEST_F(ScriptValidatorTest, EnforcesScriptSizeLimit)
    {
        ScriptValidationLimits limits;
        limits.maxScriptBytes = 1024;

        ScriptValidationResult result =
            ScriptValidator::validate(String(4096, 'a'), "oversized.material", limits);

        ASSERT_FALSE(result.ok());
        EXPECT_TRUE(hasCode(result, ScriptValidationDiagnostic::SCRIPT_TOO_LARGE));
    }

    TEST_F(ScriptValidatorTest, EnforcesBraceNestingLimit)
    {
        ScriptValidationLimits limits;
        limits.maxBraceDepth = 8;

        String script;
        for(int i = 0; i < 16; ++i) script += "block {\n";
        for(int i = 0; i < 16; ++i) script += "}\n";

        ScriptValidationResult result = ScriptValidator::validate(script, "deep.material", limits);

        ASSERT_FALSE(result.ok());
        const ScriptValidationDiagnostic* d =
            findCode(result, ScriptValidationDiagnostic::NESTING_TOO_DEEP);
        ASSERT_NE(d, nullptr);
        EXPECT_EQ(d->line, 9u);
    }

    TEST_F(ScriptValidatorTest, EnforcesTokenLimit)
    {
        ScriptValidationLimits limits;
        limits.maxTokens = 100;

        String script;
        for(int i = 0; i < 500; ++i) script += "word ";

        ScriptValidationResult result =
            ScriptValidator::validate(script, "tokens.material", limits);

        ASSERT_FALSE(result.ok());
        EXPECT_TRUE(hasCode(result, ScriptValidationDiagnostic::RESOURCE_LIMIT));
    }

    TEST_F(ScriptValidatorTest, RejectsNulByte)
    {
        const char raw[] = {'m','a','t','e','r','i','a','l',' ','A',' ','{','\0','}','\n'};
        const String script(raw, sizeof(raw));

        ScriptValidationResult result = ScriptValidator::validate(script, "nul.material");

        ASSERT_FALSE(result.ok());
        const ScriptValidationDiagnostic* d =
            findCode(result, ScriptValidationDiagnostic::BINARY_CONTENT);
        ASSERT_NE(d, nullptr);
        EXPECT_EQ(d->line, 1u);
    }

    TEST_F(ScriptValidatorTest, RejectsControlByte)
    {
        ScriptValidationResult result =
            ScriptValidator::validate("abc\x01 def\n", "control.material");

        ASSERT_FALSE(result.ok());
        EXPECT_TRUE(hasCode(result, ScriptValidationDiagnostic::BINARY_CONTENT));
    }

    TEST_F(ScriptValidatorTest, SurvivesHighByteGarbage)
    {
        String script;
        const char junk[] = {'\xff', '\xfe', static_cast<char>(0x80), '{', '}', '\n', '\t', 'a'};
        for(int i = 0; i < 10000; ++i)
            script += junk[i % 8];

        // Must simply return a result, never crash or throw.
        ScriptValidationResult result = ScriptValidator::validate(script, "garbage.material");
        (void)result;
        SUCCEED();
    }

    TEST_F(ScriptValidatorTest, ConcurrentValidationIsIndependent)
    {
        const int threadCount = 16;
        const int iterations = 200;
        std::vector<std::thread> threads;
        std::atomic<int> accepted(0);
        std::atomic<int> rejected(0);

        for(int t = 0; t < threadCount; ++t)
        {
            threads.emplace_back([&, t]() {
                for(int i = 0; i < iterations; ++i)
                {
                    const String good =
                        "material M" + StringConverter::toString(t) + "_" +
                        StringConverter::toString(i) + " { technique { pass { } } }\n";
                    if(ScriptValidator::validate(good, "good.material").ok())
                        ++accepted;

                    const String cyclic =
                        "material X : Y { }\nmaterial Y : X { }\n";
                    const ScriptValidationResult bad =
                        ScriptValidator::validate(cyclic, "bad.material");
                    if(!bad.ok() && hasCode(bad, ScriptValidationDiagnostic::CIRCULAR_INHERITANCE))
                        ++rejected;
                }
            });
        }

        for(std::thread& thread : threads)
            thread.join();

        EXPECT_EQ(accepted.load(), threadCount * iterations);
        EXPECT_EQ(rejected.load(), threadCount * iterations);
    }
}
