/*
-----------------------------------------------------------------------------
This source file is part of OGRE
(Object-oriented Graphics Rendering Engine)
For the latest info, see http://www.ogre3d.org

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
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.
-----------------------------------------------------------------------------
*/
#include "OgreStableHeaders.h"
#include "OgreScriptLexer.h"

namespace Ogre {
    static const uint32 MAX_BRACE_LAYER = 32;

    ScriptTokenList ScriptLexer::tokenize(const String &str, const String& source)
    {
        String error;
        ScriptTokenList ret = _tokenize(str, source.c_str(), error);

        if (!error.empty())
            LogManager::getSingleton().logError("ScriptLexer - " + error);

        return ret;
    }

    ScriptTokenList ScriptLexer::tokenize(const String &str, const String& source,
                                          const ScriptValidationLimits& limits,
                                          ScriptValidationDiagnosticList& errors)
    {
        String error;
        ScriptTokenList tokens = _tokenize(str, source.c_str(), error, &limits, &errors);

        // _tokenize already emitted a structured diagnostic for every lexical
        // failure; the legacy string is only populated for the old overload.
        (void)error;

        return tokens;
    }

    ScriptTokenList ScriptLexer::_tokenize(const String &str, const char* source, String& error,
                                           const ScriptValidationLimits* limits,
                                           ScriptValidationDiagnosticList* diagnostics)
    {
        // State enums
        enum{ READY = 0, COMMENT, MULTICOMMENT, WORD, QUOTE, VAR, POSSIBLECOMMENT };

        // Set up some constant characters of interest
        const wchar_t varopener = '$', quote = '\"', slash = '/', backslash = '\\', openbrace = '{', closebrace = '}', colon = ':', star = '*', cr = '\r', lf = '\n';
        char c = 0, lastc = 0;

        String lexeme;
        uint32 line = 1, state = READY, lastQuote = 0, firstOpenBrace = 0, braceLayer = 0;
        ScriptTokenList tokens;
        const uint32 maxBraceLayer = limits ? limits->maxBraceDepth : MAX_BRACE_LAYER;

        // Emits a structured diagnostic when a bounded caller is attached and
        // always mirrors the message into the legacy error string.
        auto report = [&](ScriptValidationDiagnostic::Code code, uint32 atLine, const String& message)
        {
            if(diagnostics)
                diagnostics->emplace_back(code, source ? source : "", atLine, message);
            if(error.empty())
                error = message;
        };

        // Iterate over the input
        for(char i : str)
        {
            lastc = c;
            c = i;

            // Reject binary/non-text content inline instead of requiring a
            // separate pre-scan of the whole input. Only the bounded entry
            // point supplies a diagnostics sink, so the legacy tokenize() path
            // keeps its exact historical behaviour.
            if(diagnostics)
            {
                unsigned char byte = static_cast<unsigned char>(c);
                if(byte == 0 || (byte < 0x20 && c != '\t' && c != '\n' && c != '\r'))
                {
                    report(ScriptValidationDiagnostic::BINARY_CONTENT, line,
                           StringUtil::format("non-text control character (0x%02X) at %s:%d",
                                              byte, source, line));
                    return tokens;
                }
            }

            if(c == quote)
                lastQuote = line;
            
            if(state == READY || state == WORD || state == VAR)
            {
                if(c == openbrace)
                {
                    if(braceLayer == 0)
                        firstOpenBrace = line;

                    if (braceLayer >= maxBraceLayer)
                    {
                        report(ScriptValidationDiagnostic::NESTING_TOO_DEEP, line,
                               StringUtil::format("too deeply nested open brackets '{' (max %u) at %s:%d",
                                                  maxBraceLayer, source, line));
                        return tokens;
                    }

                    braceLayer ++;
                }
                else if(c == closebrace)
                {
                    if (braceLayer == 0)
                    {
                        report(ScriptValidationDiagnostic::MISMATCHED_BRACE, line, StringUtil::format(
                            "no matching open bracket '{' found for close bracket '}' at %s:%d", source,
                            line));
                        return tokens;
                    }

                    braceLayer --;
                }
            }
            
            
            switch(state)
            {
            case READY:
                if(c == slash && lastc == slash)
                {
                    // Comment start, clear out the lexeme
                    lexeme = "";
                    state = COMMENT;
                }
                else if(c == star && lastc == slash)
                {
                    lexeme = "";
                    state = MULTICOMMENT;
                }
                else if(c == quote)
                {
                    // Clear out the lexeme ready to be filled with quotes!
                    lexeme = c;
                    state = QUOTE;
                }
                else if(c == varopener)
                {
                    // Set up to read in a variable
                    lexeme = c;
                    state = VAR;
                }
                else if(isNewline(c))
                {
                    lexeme = c;
                    setToken(lexeme, line, tokens);
                }
                else if(!isWhitespace(c))
                {
                    lexeme = c;
                    if(c == slash)
                        state = POSSIBLECOMMENT;
                    else
                        state = WORD;
                }
                break;
            case COMMENT:
                if(isNewline(c))
                {
                    lexeme = c;
                    setToken(lexeme, line, tokens);
                    state = READY;
                }
                break;
            case MULTICOMMENT:
                if(c == slash && lastc == star)
                    state = READY;
                break;
            case POSSIBLECOMMENT:
                if(c == slash && lastc == slash)
                {
                    lexeme = "";
                    state = COMMENT;
                    break;  
                }
                else if(c == star && lastc == slash)
                {
                    lexeme = "";
                    state = MULTICOMMENT;
                    break;
                }
                else
                {
                    state = WORD;
                    OGRE_FALLTHROUGH;
                }
            case WORD:
                if(isNewline(c))
                {
                    setToken(lexeme, line, tokens);
                    lexeme = c;
                    setToken(lexeme, line, tokens);
                    state = READY;
                }
                else if(isWhitespace(c))
                {
                    setToken(lexeme, line, tokens);
                    state = READY;
                }
                else if(c == openbrace || c == closebrace || c == colon)
                {
                    setToken(lexeme, line, tokens);
                    lexeme = c;
                    setToken(lexeme, line, tokens);
                    state = READY;
                }
                else
                {
                    lexeme += c;
                }
                break;
            case QUOTE:
                if(c != backslash)
                {
                    // Allow embedded quotes with escaping
                    if(c == quote && lastc == backslash)
                    {
                        lexeme += c;
                    }
                    else if(c == quote)
                    {
                        lexeme += c;
                        setToken(lexeme, line, tokens);
                        state = READY;
                    }
                    else
                    {
                        // Backtrack here and allow a backslash normally within the quote
                        if(lastc == backslash)
                            lexeme = lexeme + "\\" + c;
                        else
                            lexeme += c;
                    }
                }
                break;
            case VAR:
                if(isNewline(c))
                {
                    setToken(lexeme, line, tokens);
                    lexeme = c;
                    setToken(lexeme, line, tokens);
                    state = READY;
                }
                else if(isWhitespace(c))
                {
                    setToken(lexeme, line, tokens);
                    state = READY;
                }
                else if(c == openbrace || c == closebrace || c == colon)
                {
                    setToken(lexeme, line, tokens);
                    lexeme = c;
                    setToken(lexeme, line, tokens);
                    state = READY;
                }
                else
                {
                    lexeme += c;
                }
                break;
            }

            // Separate check for newlines just to track line numbers
            if(c == cr || (c == lf && lastc != cr))
                line++;

            // Hard token budget. A single unterminated lexeme is bounded by the
            // overall input size, so only fully emitted tokens need counting.
            if(limits && tokens.size() >= limits->maxTokens)
            {
                report(ScriptValidationDiagnostic::RESOURCE_LIMIT, line,
                       StringUtil::format("token limit (%u) exceeded at %s:%d",
                                          (uint32)limits->maxTokens, source, line));
                return tokens;
            }
        }

        // Check for valid exit states
        if(state == WORD || state == VAR)
        {
            if(!lexeme.empty())
                setToken(lexeme, line, tokens);
        }
        else
        {
            if(state == QUOTE)
            {
                report(ScriptValidationDiagnostic::UNTERMINATED_CONSTRUCT, lastQuote,
                       StringUtil::format("no matching \" found for \" at %s:%d", source, lastQuote));
                return tokens;
            }
        }
        
        // Check that all opened brackets have been closed
        if (braceLayer == 1)
        {
            report(ScriptValidationDiagnostic::MISMATCHED_BRACE, firstOpenBrace,
                   StringUtil::format("no matching closing bracket '}' for open bracket '{' at %s:%d",
                                      source, firstOpenBrace));
        }
        else if (braceLayer > 1)
        {
            report(ScriptValidationDiagnostic::MISMATCHED_BRACE, firstOpenBrace, StringUtil::format(
                "too many open brackets (%d) '{' without matching closing bracket '}' in %s", braceLayer,
                source));
        }
       
        return tokens;
    }

    void ScriptLexer::setToken(const Ogre::String &lexeme, Ogre::uint32 line, ScriptTokenList& tokens)
    {
        const char openBracket = '{', closeBracket = '}', colon = ':',
            quote = '\"', var = '$';

        ScriptToken token;
        token.line = line;
        bool ignore = false;

        // Check the user token map first
        if(lexeme.size() == 1 && isNewline(lexeme[0]))
        {
            token.type = TID_NEWLINE;
            if(!tokens.empty() && tokens.back().type == TID_NEWLINE)
                ignore = true;
        }
        else if(lexeme.size() == 1 && lexeme[0] == openBracket)
            token.type = TID_LBRACKET;
        else if(lexeme.size() == 1 && lexeme[0] == closeBracket)
            token.type = TID_RBRACKET;
        else if(lexeme.size() == 1 && lexeme[0] == colon)
            token.type = TID_COLON;
        else
        {
            token.lexeme = lexeme;

            // This is either a non-zero length phrase or quoted phrase
            if(lexeme.size() >= 2 && lexeme[0] == quote && lexeme[lexeme.size() - 1] == quote)
            {
                token.type = TID_QUOTE;
            }
            else if(lexeme.size() > 1 && lexeme[0] == var)
                token.type = TID_VARIABLE;
            else
            {
                token.type = TID_WORD;
            }
        }

        if(!ignore)
            tokens.push_back(token);
    }

    bool ScriptLexer::isWhitespace(Ogre::String::value_type c)
    {
        return c == ' ' || c == '\r' || c == '\t';
    }

    bool ScriptLexer::isNewline(Ogre::String::value_type c)
    {
        return c == '\n' || c == '\r';
    }
}
