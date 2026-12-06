// Copyright 2026 The ANGLE Project Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "compiler/translator/SoftwareRayQueryBuiltins.h"

#include <iterator>
#include <string_view>

#include "compiler/translator/IntermNode.h"
#include "compiler/translator/SoftwareRayQuerySlots.h"
#include "compiler/translator/Symbol.h"
#include "compiler/translator/SymbolTable.h"
#include "compiler/translator/Types.h"

namespace sh
{
namespace
{
struct TypeSignature
{
    TBasicType type;
    uint8_t columns;
    uint8_t rows;
};
struct HelperSignature
{
    TOperator op;
    const char *name;
    TypeSignature result;
    bool modifiesQuery;
    const TypeSignature *argumentsAfterQuery;
    size_t argumentCountAfterQuery;
};
constexpr TypeSignature kVoid       = {EbtVoid, 1, 1};
constexpr TypeSignature kBool       = {EbtBool, 1, 1};
constexpr TypeSignature kInt        = {EbtInt, 1, 1};
constexpr TypeSignature kUInt       = {EbtUInt, 1, 1};
constexpr TypeSignature kFloat      = {EbtFloat, 1, 1};
constexpr TypeSignature kVec2       = {EbtFloat, 2, 1};
constexpr TypeSignature kVec3       = {EbtFloat, 3, 1};
constexpr TypeSignature kMat4x3     = {EbtFloat, 4, 3};
constexpr TypeSignature kSelector[] = {kBool};
constexpr TypeSignature kHitT[]     = {kFloat};
// Acceleration structures are lowered to an internal scene ID at argument 1.
constexpr TypeSignature kInitialize[] = {kUInt, kUInt, kUInt, kVec3, kFloat, kVec3, kFloat};
#define SW_HELPER(op, name, result, mutates, args, count) {op, name, result, mutates, args, count}
constexpr HelperSignature kHelpers[] = {
    SW_HELPER(EOpRayQueryInitializeEXT,
              "swWorldRayQueryInitializeEXT",
              kVoid,
              true,
              kInitialize,
              7),
    SW_HELPER(EOpRayQueryProceedEXT, "swWorldRayQueryProceed", kBool, true, nullptr, 0),
    SW_HELPER(EOpRayQueryConfirmIntersectionEXT, "swWorldRayQueryConfirm", kVoid, true, nullptr, 0),
    SW_HELPER(EOpRayQueryTerminateEXT, "swWorldRayQueryTerminate", kVoid, true, nullptr, 0),
    SW_HELPER(EOpRayQueryGenerateIntersectionEXT, "swWorldRayQueryGenerate", kVoid, true, kHitT, 1),
    SW_HELPER(EOpRayQueryGetRayTMinEXT, "swWorldGetRayTMin", kFloat, false, nullptr, 0),
    SW_HELPER(EOpRayQueryGetRayFlagsEXT, "swWorldGetRayFlags", kUInt, false, nullptr, 0),
    SW_HELPER(EOpRayQueryGetWorldRayOriginEXT,
              "swWorldGetWorldRayOrigin",
              kVec3,
              false,
              nullptr,
              0),
    SW_HELPER(EOpRayQueryGetWorldRayDirectionEXT,
              "swWorldGetWorldRayDirection",
              kVec3,
              false,
              nullptr,
              0),
    SW_HELPER(EOpRayQueryGetIntersectionTypeEXT,
              "swWorldGetIntersectionType",
              kUInt,
              false,
              kSelector,
              1),
    SW_HELPER(EOpRayQueryGetIntersectionTEXT,
              "swWorldGetIntersectionT",
              kFloat,
              false,
              kSelector,
              1),
    SW_HELPER(EOpRayQueryGetIntersectionInstanceCustomIndexEXT,
              "swWorldGetIntersectionCustomIndex",
              kInt,
              false,
              kSelector,
              1),
    SW_HELPER(EOpRayQueryGetIntersectionInstanceIdEXT,
              "swWorldGetIntersectionInstanceId",
              kInt,
              false,
              kSelector,
              1),
    SW_HELPER(EOpRayQueryGetIntersectionInstanceShaderBindingTableRecordOffsetEXT,
              "swWorldGetIntersectionSbtRecordOffset",
              kUInt,
              false,
              kSelector,
              1),
    SW_HELPER(EOpRayQueryGetIntersectionGeometryIndexEXT,
              "swWorldGetIntersectionGeometryIndex",
              kInt,
              false,
              kSelector,
              1),
    SW_HELPER(EOpRayQueryGetIntersectionPrimitiveIndexEXT,
              "swWorldGetIntersectionPrimitiveIndex",
              kInt,
              false,
              kSelector,
              1),
    SW_HELPER(EOpRayQueryGetIntersectionBarycentricsEXT,
              "swWorldGetIntersectionBarycentrics",
              kVec2,
              false,
              kSelector,
              1),
    SW_HELPER(EOpRayQueryGetIntersectionFrontFaceEXT,
              "swWorldGetIntersectionFrontFace",
              kBool,
              false,
              kSelector,
              1),
    SW_HELPER(EOpRayQueryGetIntersectionObjectRayOriginEXT,
              "swWorldGetObjectRayOrigin",
              kVec3,
              false,
              kSelector,
              1),
    SW_HELPER(EOpRayQueryGetIntersectionObjectRayDirectionEXT,
              "swWorldGetObjectRayDirection",
              kVec3,
              false,
              kSelector,
              1),
    SW_HELPER(EOpRayQueryGetIntersectionObjectToWorldEXT,
              "swWorldGetObjectToWorld",
              kMat4x3,
              false,
              kSelector,
              1),
    SW_HELPER(EOpRayQueryGetIntersectionWorldToObjectEXT,
              "swWorldGetWorldToObject",
              kMat4x3,
              false,
              kSelector,
              1),
    SW_HELPER(EOpRayQueryGetIntersectionCandidateAABBOpaqueEXT,
              "swWorldGetCandidateAabbOpaque",
              kBool,
              false,
              nullptr,
              0),
};
#undef SW_HELPER
static_assert(std::size(kHelpers) ==
              EOpRayQueryGetIntersectionCandidateAABBOpaqueEXT - EOpRayQueryInitializeEXT + 1);

bool Matches(const TType &type, const TypeSignature &signature)
{
    return !type.isArray() && type.getBasicType() == signature.type &&
           type.getNominalSize() == signature.columns && type.getSecondarySize() == signature.rows;
}

const HelperSignature *GetSignature(TOperator op)
{
    if (op < EOpRayQueryInitializeEXT || op > EOpRayQueryGetIntersectionCandidateAABBOpaqueEXT)
    {
        return nullptr;
    }
    const auto &signature = kHelpers[static_cast<size_t>(op - EOpRayQueryInitializeEXT)];
    return signature.op == op ? &signature : nullptr;
}

bool IsInputParameter(TQualifier qualifier)
{
    return qualifier == EvqParamIn;
}

const TFunction *Find(const TIntermBlock *library, const HelperSignature &signature)
{
    if (!library)
    {
        return nullptr;
    }
    const TFunction *found = nullptr;
    for (TIntermNode *node : *library->getSequence())
    {
        TIntermFunctionDefinition *definition = node->getAsFunctionDefinition();
        if (!definition)
        {
            continue;
        }
        const TFunction *function = definition->getFunction();
        const auto name           = function->name();
        if (std::string_view(name.data(), name.length()) != signature.name)
        {
            continue;
        }
        if (found || !Matches(function->getReturnType(), signature.result) ||
            function->getParamCount() != signature.argumentCountAfterQuery + 1)
        {
            return nullptr;
        }
        const TType &query = function->getParam(0)->getType();
        if (query.isArray() || query.getBasicType() != EbtStruct || !query.getStruct() ||
            (signature.modifiesQuery ? query.getQualifier() != EvqParamInOut
                                     : !IsInputParameter(query.getQualifier())))
        {
            return nullptr;
        }
        for (size_t index = 0; index < signature.argumentCountAfterQuery; ++index)
        {
            const TType &argument = function->getParam(index + 1)->getType();
            if (!IsInputParameter(argument.getQualifier()) ||
                !Matches(argument, signature.argumentsAfterQuery[index]))
            {
                return nullptr;
            }
        }
        found = function;
    }
    return found;
}
}  // namespace

const TFunction *FindSoftwareRayQueryHelper(const TIntermBlock *library, TOperator op)
{
    const HelperSignature *signature = GetSignature(op);
    return signature ? Find(library, *signature) : nullptr;
}

TVariable *CreateSoftwareRayQueryState(TSymbolTable *symbols,
                                       const TIntermBlock *library,
                                       uint32_t count)
{
    const TFunction *helper = FindSoftwareRayQueryHelper(library, EOpRayQueryGetRayFlagsEXT);
    if (!symbols || !helper || count == 0)
        return nullptr;
    TType *type = new TType(helper->getParam(0)->getType());
    type->setQualifier(EvqGlobal);
    type->makeArray(count);
    return new TVariable(symbols, kEmptyImmutableString, type, SymbolType::AngleInternal);
}

TIntermAggregate *BuildSoftwareRayQueryBuiltinCall(
    TIntermAggregate *call,
    const TIntermBlock *library,
    const TVariable *state,
    const SoftwareRayQuerySlots &slots,
    const SoftwareRayQueryParameterHandles &parameters,
    TIntermTyped *sceneHandle)
{
    if (!call || !state)
        return nullptr;
    const HelperSignature *signature = GetSignature(call->getOp());
    const TFunction *helper = FindSoftwareRayQueryHelper(library, call->getOp());
    const TType &stateType = state->getType();
    if (!signature || !helper || stateType.getQualifier() != EvqGlobal ||
        stateType.getNumArraySizes() != 1 || stateType.getOutermostArraySize() != slots.totalCount() ||
        stateType.getStruct() != helper->getParam(0)->getType().getStruct() ||
        !Matches(call->getType(), signature->result))
        return nullptr;
    const TIntermSequence &original = *call->getSequence();
    if (original.size() != helper->getParamCount() || original.empty())
        return nullptr;
    const bool initialize = call->getOp() == EOpRayQueryInitializeEXT;
    if (initialize != (sceneHandle != nullptr) ||
        (sceneHandle && !Matches(sceneHandle->getType(), kUInt)))
        return nullptr;
    TIntermTyped *query = original[0]->getAsTyped();
    if (!query || query->isArray())
        return nullptr;
    TIntermTyped *handle = BuildSoftwareRayQueryHandle(query, slots, parameters);
    if (!handle)
        return nullptr;
    TIntermSequence arguments;
    arguments.reserve(original.size());
    arguments.push_back(new TIntermBinary(EOpIndexIndirect, new TIntermSymbol(state), handle));
    for (size_t i = 1; i < original.size(); ++i)
    {
        TIntermTyped *argument = original[i]->getAsTyped();
        if (!argument)
            return nullptr;
        if (initialize && i == 1)
        {
            if (argument->getBasicType() != EbtAccelerationStructureNGE || argument->isArray())
                return nullptr;
            argument = sceneHandle;
        }
        if (!Matches(argument->getType(), signature->argumentsAfterQuery[i - 1]))
            return nullptr;
        arguments.push_back(argument);
    }
    TIntermAggregate *result = TIntermAggregate::CreateFunctionCall(*helper, &arguments);
    result->setLine(call->getLine());
    return result;
}

bool ValidateSoftwareRayQueryHelpers(const TIntermBlock *library, const char **failedHelper)
{
    const TStructure *queryType = nullptr;
    for (const HelperSignature &signature : kHelpers)
    {
        const TFunction *function = FindSoftwareRayQueryHelper(library, signature.op);
        if (GetSignature(signature.op) != &signature || !function ||
            (queryType && function->getParam(0)->getType().getStruct() != queryType))
        {
            if (failedHelper)
            {
                *failedHelper = signature.name;
            }
            return false;
        }
        queryType = function->getParam(0)->getType().getStruct();
    }
    return true;
}
// This runs only on the trusted helper tree, after its private symbol-table
// scope will no longer be used for name lookup.  The names and unique IDs stay
// unchanged; ANGLE's output backends distinguish internal names from user names.
class SoftwareRayQueryLibraryInternalizer final
{
  public:
    bool run(TIntermBlock *library)
    {
        if (!library)
        {
            return false;
        }
        TIntermSequence *nodes = library->getSequence();
        size_t mainCount       = 0;
        for (auto it = nodes->begin(); it != nodes->end();)
        {
            TIntermNode *node                     = *it;
            TIntermFunctionDefinition *definition = node->getAsFunctionDefinition();
            if (definition && definition->getFunction()->isMain())
            {
                ++mainCount;
                it = nodes->erase(it);
                continue;
            }
            if (definition)
            {
                if (!internalize(definition->getFunction()) ||
                    !internalizeType(definition->getFunction()->getReturnType()))
                {
                    return false;
                }
            }
            else if (TIntermFunctionPrototype *prototype = node->getAsFunctionPrototypeNode())
            {
                if (!internalize(prototype->getFunction()) ||
                    !internalizeType(prototype->getFunction()->getReturnType()))
                {
                    return false;
                }
            }
            else if (TIntermDeclaration *declaration = node->getAsDeclarationNode())
            {
                for (TIntermNode *declarator : *declaration->getSequence())
                {
                    TIntermSymbol *symbol = declarator->getAsSymbolNode();
                    if (!symbol)
                    {
                        TIntermBinary *initializer = declarator->getAsBinaryNode();
                        symbol = initializer ? initializer->getLeft()->getAsSymbolNode() : nullptr;
                    }
                    if (!symbol || !internalize(&symbol->variable()) ||
                        !internalizeType(symbol->getType()))
                    {
                        return false;
                    }
                }
            }
            else
            {
                // No unrecognized global declarations may be inserted later.
                return false;
            }
            ++it;
        }
        return mainCount == 1;
    }

  private:
    bool internalize(const TSymbol *symbol)
    {
        if (!symbol)
        {
            return false;
        }
        if (symbol->symbolType() == SymbolType::UserDefined)
        {
            const_cast<TSymbol *>(symbol)->mSymbolType = SymbolType::AngleInternal;
            return true;
        }
        return symbol->symbolType() == SymbolType::AngleInternal ||
               symbol->symbolType() == SymbolType::Empty;
    }

    bool internalizeType(const TType &type)
    {
        const TFieldListCollection *fields = nullptr;
        if (const TStructure *structure = type.getStruct())
        {
            if (!internalize(structure))
            {
                return false;
            }
            fields = structure;
        }
        else if (const TInterfaceBlock *block = type.getInterfaceBlock())
        {
            if (!internalize(block))
            {
                return false;
            }
            fields = block;
        }
        if (fields)
        {
            for (const TField *field : fields->fields())
            {
                if (!internalizeType(*field->type()))
                {
                    return false;
                }
            }
        }
        return true;
    }
};

bool InternalizeSoftwareRayQueryLibrary(TIntermBlock *library)
{
    SoftwareRayQueryLibraryInternalizer internalizer;
    return internalizer.run(library);
}
}  // namespace sh
