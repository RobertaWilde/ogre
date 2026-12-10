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
#ifndef __ScriptValidator_H__
#define __ScriptValidator_H__

#include "OgreScriptCompiler.h"
#include "OgreHeaderPrefix.h"

namespace Ogre
{
    /** \addtogroup Core
    *  @{
    */
    /** \addtogroup General
    *  @{
    */

    /** Hard resource limits applied while validating a single script.

        Every limit is enforced explicitly, so a malicious or corrupt input can
        never make the parser allocate without bound or recurse past the stack
        guard. The defaults are deliberately generous for hand written material
        scripts while staying far below any process memory limit.
    */
    struct _OgreExport ScriptValidationLimits
    {
        /// Maximum accepted script size in bytes.
        size_t maxScriptBytes;
        /// Maximum number of tokens produced by the lexer.
        size_t maxTokens;
        /// Maximum number of concrete syntax tree nodes produced by the parser.
        size_t maxNodes;
        /// Maximum brace nesting depth (lexer and parser share this bound).
        uint32 maxBraceDepth;

        ScriptValidationLimits()
            : maxScriptBytes(16u * 1024u * 1024u)
            , maxTokens(4u * 1024u * 1024u)
            , maxNodes(2u * 1024u * 1024u)
            , maxBraceDepth(32u)
        {
        }
    };

    /** A single, precisely located validation failure.

        @c line is always a 1-based line number inside the validated source.
        It is 0 only when the failure cannot be attributed to a specific line
        (for example an overall size limit violation).
    */
    struct _OgreExport ScriptValidationDiagnostic
    {
        enum Code
        {
            /// Input exceeds ScriptValidationLimits::maxScriptBytes.
            SCRIPT_TOO_LARGE,
            /// Input contains NUL bytes or other non-text control characters.
            BINARY_CONTENT,
            /// A quoted string, comment or brace construct is not terminated.
            UNTERMINATED_CONSTRUCT,
            /// A closing brace has no matching opening brace, or vice versa.
            MISMATCHED_BRACE,
            /// Braces are nested deeper than the configured limit.
            NESTING_TOO_DEEP,
            /// The token or node count exceeds the configured limit.
            RESOURCE_LIMIT,
            /// The grammar expected another token at the reported position.
            MISSING_FIELD,
            /// A named object (material, program, compositor, ...) has no name.
            MISSING_OBJECT_NAME,
            /// A colon inheritance clause names an object that does not exist.
            UNKNOWN_BASE,
            /// The inheritance chain loops back to one of its members.
            CIRCULAR_INHERITANCE,
            /// Anything the parser rejected without a more specific code.
            SYNTAX_ERROR
        };

        Code code;
        String file;
        uint32 line;
        String message;

        ScriptValidationDiagnostic()
            : code(SYNTAX_ERROR), line(0)
        {
        }

        ScriptValidationDiagnostic(Code inCode, const String& inFile, uint32 inLine, const String& inMessage)
            : code(inCode), file(inFile), line(inLine), message(inMessage)
        {
        }
    };

    typedef std::vector<ScriptValidationDiagnostic> ScriptValidationDiagnosticList;

    /** Outcome of a ScriptValidator run.

        On success @c nodes holds the fully parsed concrete syntax tree and can
        be handed straight to ScriptCompiler::compile(). On failure @c nodes is
        null and @c diagnostics describes every detected problem, ordered by
        source position.
    */
    class _OgreExport ScriptValidationResult
    {
    public:
        ScriptValidationResult() : mOk(false) {}

        bool ok() const { return mOk; }
        const ScriptValidationDiagnosticList& getDiagnostics() const { return mDiagnostics; }
        const SharedPtr<ConcreteNodeList>& getNodes() const { return mNodes; }

        /// Returns a human readable, newline separated report for logging.
        String formatReport() const;

    private:
        friend class ScriptValidator;

        bool mOk;
        ScriptValidationDiagnosticList mDiagnostics;
        SharedPtr<ConcreteNodeList> mNodes;
    };

    /** Stateless material script validation front end.

        The validator owns no mutable member data and has no singleton
        dependencies, so its methods are reentrant and may run concurrently on
        independent threads; each invocation keeps all working state on the
        stack or inside the returned result object. It performs one bounded
        lexer/parser pass and therefore adds no asymptotic cost over the
        existing loading path.
    */
    class _OgreExport ScriptValidator
    {
    public:
        /** Validates raw script text.

            @param source Script contents as read from disk or memory.
            @param sourceName File name or stream name used in diagnostics.
            @param limits Hard resource limits for this invocation.
        */
        static ScriptValidationResult validate(const String& source, const String& sourceName,
                                               const ScriptValidationLimits& limits = ScriptValidationLimits());

        /** Validates an already parsed concrete syntax tree.

            This entry point is used when the caller already owns a token stream
            (for example a chunk expanded from a variable). It performs the
            structural and semantic checks only and never re-lexes the input.
        */
        static ScriptValidationResult validateNodes(const SharedPtr<ConcreteNodeList>& nodes,
                                                     const String& sourceName,
                                                     const ScriptValidationLimits& limits = ScriptValidationLimits());
    };

    /** @} */
    /** @} */
}

#include "OgreHeaderSuffix.h"

#endif
