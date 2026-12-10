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

#include "OgreStableHeaders.h"
#include "OgreScriptValidator.h"
#include "OgreScriptLexer.h"
#include "OgreScriptParser.h"
#include "OgreScriptCompiler.h"

namespace Ogre
{
    namespace
    {
        // Object classes whose translator rejects an empty name with
        // CE_OBJECTNAMEEXPECTED. Only top-level objects are checked so that
        // anonymous nested blocks (techniques, passes, texture units, ...)
        // keep validating successfully.
        bool requiresName(const String& cls)
        {
            static const char* const namedClasses[] = {
                "material",
                "vertex_program",
                "geometry_program",
                "fragment_program",
                "tessellation_hull_program",
                "tessellation_domain_program",
                "compute_program",
                "mesh_program",
                "task_program",
                "particle_system",
                "compositor",
                "sampler"
            };

            for(const char* named : namedClasses)
            {
                if(cls == named)
                    return true;
            }
            return false;
        }

        // A CST object is a header WORD/QUOTE node whose children contain an
        // LBRACE/RBRACE pair: header children = [class? name? ':'? '{' body '}'].
        // "abstract" objects keep the "abstract" word as their header and put
        // the class keyword first among the children.
        struct ObjectInfo
        {
            const ConcreteNode* header;
            const ConcreteNode* clsNode;     // never null
            const ConcreteNode* nameNode;    // null when unnamed
            const ConcreteNode* colon;       // null without inheritance
            bool topLevel;

            const String& cls() const { return clsNode->token; }
            const String& name() const
            {
                static const String empty;
                return nameNode ? nameNode->token : empty;
            }
        };

        // Collects every object in the tree iteratively and records inheritance
        // edges and missing names. The explicit stack guarantees that pathological
        // nesting cannot overflow the call stack of the validator itself.
        void collectObjects(const ConcreteNodeList& roots,
                            std::vector<ObjectInfo>& objects,
                            ScriptValidationDiagnosticList& errors,
                            const String& source)
        {
            struct Frame
            {
                const ConcreteNodeList* siblings;
                bool topLevel;
            };
            std::vector<Frame> stack;
            stack.reserve(128);
            objects.reserve(512);
            stack.push_back(Frame{&roots, true});

            while(!stack.empty())
            {
                Frame frame = stack.back();
                stack.pop_back();

                const ConcreteNodeList& siblings = *frame.siblings;
                for(const ConcreteNodePtr& member : siblings)
                {
                    const ConcreteNode* node = member.get();
                    if(node->type != CNT_WORD && node->type != CNT_QUOTE)
                        continue;
                    // Leaf properties and atoms have no children and therefore
                    // cannot be object headers; skip the scan entirely.
                    if(node->children.empty())
                        continue;

                    // A single pass over the header children decides whether
                    // this is an object (it owns an LBRACE) and extracts the
                    // class, name and inheritance clause in the same walk.
                    const ConcreteNode* brace = 0;
                    const ConcreteNode* colon = 0;
                    const ConcreteNode* firstWord = 0;
                    const ConcreteNode* secondWord = 0;
                    for(const ConcreteNodePtr& child : node->children)
                    {
                        if(child->type == CNT_LBRACE)
                            brace = child.get();
                        else if(child->type == CNT_COLON)
                            colon = child.get();
                        else if(child->type == CNT_WORD || child->type == CNT_QUOTE)
                        {
                            if(!firstWord)
                                firstWord = child.get();
                            else if(!secondWord)
                                secondWord = child.get();
                        }
                    }

                    // Property nodes never contain a brace; only object headers do.
                    if(!brace)
                        continue;

                    ObjectInfo info;
                    info.header = node;
                    info.topLevel = frame.topLevel;
                    info.colon = colon;

                    if(node->token == "abstract" && firstWord)
                    {
                        // "abstract material Foo { ... }"
                        info.clsNode = firstWord;
                        info.nameNode = secondWord;
                    }
                    else
                    {
                        // "material Foo : Bar { ... }": class is the header
                        // token itself and the first child word is the name.
                        info.clsNode = node;
                        info.nameNode = firstWord;
                    }

                    if(info.topLevel && !info.nameNode && requiresName(info.cls()))
                    {
                        errors.emplace_back(ScriptValidationDiagnostic::MISSING_OBJECT_NAME,
                                            source, node->line,
                                            StringUtil::format("%s at %s:%d is missing a name",
                                                               info.cls().c_str(), source.c_str(),
                                                               node->line));
                    }

                    // Descend into the object body (children of the '{').
                    if(brace)
                        stack.push_back(Frame{&brace->children, false});

                    // Record every object. Inheritance targets are resolved
                    // against top-level objects (matching ScriptCompiler's
                    // locateTarget), but any object - including nested passes
                    // and techniques - may carry a colon clause that needs to
                    // be checked for unknown bases and cycles.
                    objects.push_back(info);
                }
            }
        }

        // Builds the inheritance graph of named top-level objects and flags both
        // references to unknown bases and inheritance cycles. Cycle detection
        // uses an iterative DFS with three-colour marking, so no recursion depth
        // is ever proportional to script nesting.
        void checkInheritance(const std::vector<ObjectInfo>& objects,
                              ScriptValidationDiagnosticList& errors,
                              const String& source)
        {
            // Fast path: with no inheritance clause anywhere there can be no
            // unknown base and no cycle, so skip the index and graph walk.
            bool anyInheritance = false;
            for(const ObjectInfo& object : objects)
            {
                if(object.colon && !object.colon->children.empty())
                {
                    anyInheritance = true;
                    break;
                }
            }
            if(!anyInheritance)
                return;

            // Index named top-level objects by name. Strings are referenced,
            // not copied, so building the index only allocates hash buckets.
            struct NameRef
            {
                size_t operator()(const String* key) const { return std::hash<String>()(*key); }
            };
            struct StringEq
            {
                bool operator()(const String* a, const String* b) const { return *a == *b; }
            };
            typedef std::unordered_map<const String*, const ObjectInfo*, NameRef, StringEq> NameIndex;
            NameIndex byName;
            byName.reserve(objects.size());
            for(const ObjectInfo& object : objects)
            {
                if(object.topLevel && object.nameNode)
                    byName[&object.nameNode->token] = &object;
            }

            // Colours are kept in a parallel vector instead of a per-name map,
            // again avoiding one allocation per object.
            std::vector<unsigned char> colour(objects.size(), 0); // 0 white, 1 grey, 2 black

            for(size_t rootIdx = 0; rootIdx < objects.size(); ++rootIdx)
            {
                // A DFS root is any object that actually has inheritance
                // edges. Targets, in contrast, remain restricted to named
                // top-level objects, mirroring ScriptCompiler::locateTarget.
                const ObjectInfo& rootObj = objects[rootIdx];
                if(!rootObj.colon || rootObj.colon->children.empty() || colour[rootIdx] != 0)
                    continue;

                // Stack entries: object to visit plus the next base edge to take.
                struct Step
                {
                    size_t objectIdx;
                    ConcreteNodeList::const_iterator nextBase;
                };
                std::vector<Step> path;
                path.reserve(32);
                path.push_back(Step{rootIdx, rootObj.colon->children.begin()});
                colour[rootIdx] = 1;

                while(!path.empty())
                {
                    Step& step = path.back();
                    const ObjectInfo& current = objects[step.objectIdx];

                    if(!current.colon || step.nextBase == current.colon->children.end())
                    {
                        colour[step.objectIdx] = 2;
                        path.pop_back();
                        continue;
                    }

                    const ConcreteNode& baseNode = **step.nextBase;
                    ++step.nextBase;
                    NameIndex::const_iterator found = byName.find(&baseNode.token);
                    if(found == byName.end())
                    {
                        errors.emplace_back(ScriptValidationDiagnostic::UNKNOWN_BASE,
                                            source, current.header->line,
                                            StringUtil::format("%s \"%s\" inherits from unknown object \"%s\" at %s:%d",
                                                               current.cls().c_str(),
                                                               current.name().c_str(),
                                                               baseNode.token.c_str(), source.c_str(),
                                                               current.header->line));
                        continue;
                    }

                    const ObjectInfo* target = found->second;
                    size_t targetIdx = static_cast<size_t>(target - &objects[0]);
                    const int baseColour = colour[targetIdx];
                    if(baseColour == 1)
                    {
                        errors.emplace_back(ScriptValidationDiagnostic::CIRCULAR_INHERITANCE,
                                            source, current.header->line,
                                            StringUtil::format("circular inheritance detected while resolving "
                                                               "\"%s\" -> \"%s\" at %s:%d",
                                                               current.name().c_str(),
                                                               baseNode.token.c_str(), source.c_str(),
                                                               current.header->line));
                    }
                    else if(baseColour == 0)
                    {
                        colour[targetIdx] = 1;
                        const ObjectInfo& next = objects[targetIdx];
                        path.push_back(Step{targetIdx, next.colon ? next.colon->children.begin()
                                                                    : ConcreteNodeList::const_iterator()});
                    }
                }
            }
        }
    }

    String ScriptValidationResult::formatReport() const
    {
        String report;
        for(const ScriptValidationDiagnostic& diagnostic : mDiagnostics)
        {
            if(!report.empty())
                report += "\n";
            report += StringUtil::format("%s:%u: %s", diagnostic.file.c_str(),
                                         diagnostic.line, diagnostic.message.c_str());
        }
        return report;
    }

    ScriptValidationResult ScriptValidator::validate(const String& source, const String& sourceName,
                                                      const ScriptValidationLimits& limits)
    {
        ScriptValidationResult result;
        ScriptValidationDiagnosticList& errors = result.mDiagnostics;

        // Hard input bound before any allocation proportional to the content.
        if(source.size() > limits.maxScriptBytes)
        {
            errors.emplace_back(ScriptValidationDiagnostic::SCRIPT_TOO_LARGE, sourceName, 0,
                                StringUtil::format("script size %u bytes exceeds limit of %u bytes",
                                                   (uint32)source.size(), (uint32)limits.maxScriptBytes));
            return result;
        }

        ScriptTokenList tokens = ScriptLexer::tokenize(source, sourceName, limits, errors);
        if(!errors.empty())
            return result;

        ConcreteNodeListPtr nodes = ScriptParser::parse(tokens, sourceName, limits, errors);
        if(!errors.empty() || !nodes)
            return result;

        std::vector<ObjectInfo> objects;
        collectObjects(*nodes, objects, errors, sourceName);
        checkInheritance(objects, errors, sourceName);

        if(errors.empty())
        {
            result.mNodes = nodes;
            result.mOk = true;
        }
        return result;
    }

    ScriptValidationResult ScriptValidator::validateNodes(const SharedPtr<ConcreteNodeList>& nodes,
                                                          const String& sourceName,
                                                          const ScriptValidationLimits& limits)
    {
        ScriptValidationResult result;
        if(!nodes)
        {
            result.mDiagnostics.emplace_back(ScriptValidationDiagnostic::SYNTAX_ERROR, sourceName, 0,
                                             "null concrete node list");
            return result;
        }

        std::vector<ObjectInfo> objects;
        collectObjects(*nodes, objects, result.mDiagnostics, sourceName);
        checkInheritance(objects, result.mDiagnostics, sourceName);

        // Object records cannot outnumber the configured node budget; this
        // keeps this entry point bounded even when the caller built the CST
        // through a path other than the bounded parser.
        if(objects.size() > limits.maxNodes)
        {
            result.mDiagnostics.emplace_back(ScriptValidationDiagnostic::RESOURCE_LIMIT, sourceName, 0,
                                             StringUtil::format("node limit (%u) exceeded in %s",
                                                                (uint32)limits.maxNodes,
                                                                sourceName.c_str()));
        }

        if(result.mDiagnostics.empty())
        {
            result.mNodes = nodes;
            result.mOk = true;
        }
        return result;
    }
}
