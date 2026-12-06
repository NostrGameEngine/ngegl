// Copyright 2026 The ANGLE Project Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "compiler/translator/SoftwareRayQueryScenes.h"

#include <algorithm>

#include "compiler/translator/IntermNode.h"
#include "compiler/translator/SoftwareRayQuerySlotLayout.h"
#include "compiler/translator/StaticType.h"
#include "compiler/translator/Symbol.h"
#include "compiler/translator/tree_util/IntermNode_util.h"
#include "compiler/translator/tree_util/IntermTraverse.h"

namespace sh
{
namespace
{
class FindSceneDeclarations final : public TIntermTraverser
{
  public:
    FindSceneDeclarations() : TIntermTraverser(true, false, false) {}
    bool visitDeclaration(Visit, TIntermDeclaration *declaration) override
    {
        for (TIntermNode *declarator : *declaration->getSequence())
        {
            TIntermSymbol *symbol = declarator->getAsSymbolNode();
            if (symbol && symbol->getBasicType() == EbtAccelerationStructureNGE &&
                symbol->getQualifier() == EvqUniform)
                variables.push_back(&symbol->variable());
        }
        return true;
    }
    std::vector<const TVariable *> variables;
};

TIntermTyped *BuildScene(TIntermTyped *expression,
                         const SoftwareRayQuerySceneParameters &parameters)
{
    if (!expression || expression->getBasicType() != EbtAccelerationStructureNGE)
        return nullptr;
    if (TIntermSymbol *symbol = expression->getAsSymbolNode())
    {
        const TType &type = symbol->getType();
        if (type.getQualifier() == EvqUniform)
        {
            const int binding = type.getLayoutQualifier().binding;
            const auto &sizes = type.getArraySizes();
            uint32_t count = 0;
            if (binding < 0 || !CheckedSoftwareRayQuerySlotCount(
                                   sizes.data(), sizes.size(), static_cast<uint32_t>(binding), &count))
                return nullptr;
            return CreateUIntNode(static_cast<uint32_t>(binding));
        }
        auto found = parameters.find(symbol->uniqueId().get());
        if (found == parameters.end() || !found->second ||
            found->second->getType().getBasicType() != EbtUInt ||
            !found->second->getType().isScalar())
            return nullptr;
        return new TIntermSymbol(found->second);
    }
    if (TIntermBinary *binary = expression->getAsBinaryNode())
    {
        if (binary->getOp() == EOpComma)
        {
            TIntermTyped *left = binary->getLeft()->getBasicType() == EbtAccelerationStructureNGE
                                      ? BuildScene(binary->getLeft(), parameters)
                                      : binary->getLeft()->deepCopy();
            TIntermTyped *right = BuildScene(binary->getRight(), parameters);
            return left && right ? new TIntermBinary(EOpComma, left, right) : nullptr;
        }
        if (binary->getOp() == EOpIndexDirect || binary->getOp() == EOpIndexIndirect)
        {
            const auto &sizes = binary->getLeft()->getType().getArraySizes();
            uint32_t stride = 0;
            if (sizes.empty() || !CheckedSoftwareRayQuerySlotCount(
                                     sizes.data(), sizes.size() - 1, 0, &stride))
                return nullptr;
            TIntermTyped *base = BuildScene(binary->getLeft(), parameters);
            TIntermTyped *index = binary->getRight()->deepCopy();
            if (!base || (index->getBasicType() != EbtInt && index->getBasicType() != EbtUInt) ||
                !index->getType().isScalar())
                return nullptr;
            if (index->getBasicType() == EbtInt)
                index = TIntermAggregate::CreateConstructor(
                    *StaticType::GetBasic<EbtUInt, EbpHigh>(), {index});
            if (stride != 1)
                index = new TIntermBinary(EOpMul, index, CreateUIntNode(stride));
            return new TIntermBinary(EOpAdd, base, index);
        }
        return nullptr;
    }
    if (TIntermTernary *ternary = expression->getAsTernaryNode())
    {
        TIntermTyped *yes = BuildScene(ternary->getTrueExpression(), parameters);
        TIntermTyped *no = BuildScene(ternary->getFalseExpression(), parameters);
        return yes && no ? new TIntermTernary(ternary->getCondition()->deepCopy(), yes, no) : nullptr;
    }
    return nullptr;
}
}  // namespace

bool SoftwareRayQuerySceneBindings::collect(TIntermBlock *root, uint32_t bindingLimit)
{
    mBindings.clear();
    mById.clear();
    if (!root) return false;
    FindSceneDeclarations collector;
    root->traverse(&collector);
    for (const TVariable *variable : collector.variables)
    {
        const int id = variable->uniqueId().get();
        if (mById.find(id) != mById.end()) continue;
        const auto &type = variable->getType();
        const int first = type.getLayoutQualifier().binding;
        const auto &sizes = type.getArraySizes();
        uint32_t count = 0;
        if (first < 0 || !CheckedSoftwareRayQuerySlotCount(
                             sizes.data(), sizes.size(), static_cast<uint32_t>(first), &count) ||
            uint64_t{static_cast<uint32_t>(first)} + count > bindingLimit)
        {
            mBindings.clear();
            mById.clear();
            return false;
        }
        mById.emplace(id, mBindings.size());
        mBindings.push_back({variable, static_cast<uint32_t>(first), count});
    }
    return true;
}

bool SoftwareRayQuerySceneBindings::retainActiveUniforms(const std::vector<std::string> &activeNames)
{
    std::vector<Binding> active;
    for (const Binding &binding : mBindings)
    {
        const auto &name = binding.variable->name();
        const std::string nameString(name.data(), name.length());
        if (std::find(activeNames.begin(), activeNames.end(), nameString) != activeNames.end())
            active.push_back(binding);
    }
    if (active.size() != activeNames.size())
        return false;
    mBindings = std::move(active);
    mById.clear();
    for (size_t index = 0; index < mBindings.size(); ++index)
        mById.emplace(mBindings[index].variable->uniqueId().get(), index);
    return true;
}

void SoftwareRayQuerySceneBindings::removeOverlapsForLinkValidation()
{
    std::vector<Binding> disjoint;
    for (const Binding &candidate : mBindings)
    {
        bool overlaps = false;
        for (const Binding &kept : disjoint)
        {
            if (uint64_t{candidate.first} < uint64_t{kept.first} + kept.count &&
                uint64_t{kept.first} < uint64_t{candidate.first} + candidate.count)
            {
                overlaps = true;
                break;
            }
        }
        if (!overlaps)
            disjoint.push_back(candidate);
    }
    mBindings = std::move(disjoint);
    mById.clear();
    for (size_t index = 0; index < mBindings.size(); ++index)
        mById.emplace(mBindings[index].variable->uniqueId().get(), index);
}

const SoftwareRayQuerySceneBindings::Binding *SoftwareRayQuerySceneBindings::find(
    const TVariable &variable) const
{
    const auto found = mById.find(variable.uniqueId().get());
    return found == mById.end() ? nullptr : &mBindings[found->second];
}

bool SoftwareRayQuerySceneBindings::resolve(uint32_t logicalBinding,
                                             const Binding **bindingOut,
                                             uint32_t *elementOut) const
{
    if (!bindingOut || !elementOut) return false;
    const Binding *match = nullptr;
    uint32_t element = 0;
    for (const Binding &binding : mBindings)
    {
        if (logicalBinding >= binding.first &&
            uint64_t{logicalBinding} < uint64_t{binding.first} + binding.count)
        {
            if (match) return false;
            match = &binding;
            element = logicalBinding - binding.first;
        }
    }
    if (!match) return false;
    *bindingOut = match;
    *elementOut = element;
    return true;
}

bool SoftwareRayQuerySceneBindings::makeResourceSource(
    const std::vector<std::array<uint32_t, angle::software_ray::kScenePartCount>> &allocations,
    uint32_t sceneLimit, std::string *out) const
{
    if (allocations.size() != mBindings.size())
        return false;
    std::vector<SoftwareRayQueryResourceRange> ranges;
    ranges.reserve(mBindings.size());
    for (size_t index = 0; index < mBindings.size(); ++index)
        ranges.push_back({mBindings[index].first, mBindings[index].count, allocations[index]});
    return BuildSoftwareRayQueryResourceSource(std::move(ranges), sceneLimit, out);
}

bool SoftwareRayQuerySceneBindings::collectResourceMappings(
    const TIntermBlock *library, std::vector<ResourceMapping> *out) const
{
    if (!library || !out)
        return false;
    constexpr const char *partNames[] = {"World", "Nodes", "Geometry", "Indices", "Metadata"};
    static_assert(sizeof(partNames) / sizeof(partNames[0]) == angle::software_ray::kScenePartCount);
    std::vector<ResourceMapping> result;
    std::vector<int> resourceIds;
    std::vector<int> blockIds;
    uint64_t nextBinding = 0;
    for (const Binding &binding : mBindings)
    {
        for (uint32_t part = 0; part < angle::software_ray::kScenePartCount; ++part)
        {
            const std::string expected = "swScene" + std::to_string(binding.first) + partNames[part];
            const TVariable *match = nullptr;
            for (TIntermNode *entry : *library->getSequence())
            {
                TIntermDeclaration *declaration = entry->getAsDeclarationNode();
                if (!declaration)
                    continue;
                for (TIntermNode *item : *declaration->getSequence())
                {
                    const TIntermSymbol *symbol = item->getAsSymbolNode();
                    if (!symbol || symbol->getBasicType() != EbtInterfaceBlock)
                        continue;
                    const auto name = symbol->variable().name();
                    if (std::string(name.data(), name.length()) != expected)
                        continue;
                    if (match)
                        return false;
                    match = &symbol->variable();
                }
            }
            if (!match || !match->getType().isInterfaceBlock() ||
                match->getType().getQualifier() != EvqBuffer ||
                match->getType().getNumArraySizes() != 1 ||
                match->getType().getOutermostArraySize() != binding.count)
                return false;
            const TInterfaceBlock *block = match->getType().getInterfaceBlock();
            if (!block || block->blockBinding() < 0 ||
                static_cast<uint64_t>(block->blockBinding()) != nextBinding)
                return false;
            const int resourceId = match->uniqueId().get();
            const int blockId = block->uniqueId().get();
            if (std::find(resourceIds.begin(), resourceIds.end(), resourceId) != resourceIds.end() ||
                std::find(blockIds.begin(), blockIds.end(), blockId) != blockIds.end())
                return false;
            resourceIds.push_back(resourceId);
            blockIds.push_back(blockId);
            result.push_back({binding.variable->uniqueId().get(), resourceId, blockId,
                              binding.first, binding.count,
                              static_cast<angle::software_ray::ScenePart>(part),
                              static_cast<uint32_t>(nextBinding), 0});
            nextBinding += binding.count;
        }
    }
    size_t actualBlocks = 0;
    for (TIntermNode *entry : *library->getSequence())
        if (TIntermDeclaration *declaration = entry->getAsDeclarationNode())
            for (TIntermNode *item : *declaration->getSequence())
                if (const TIntermSymbol *symbol = item->getAsSymbolNode())
                    actualBlocks += symbol->getBasicType() == EbtInterfaceBlock;
    if (actualBlocks != result.size())
        return false;
    *out = std::move(result);
    return true;
}

bool SoftwareRayQuerySceneBindings::makeMetalResourceSource(uint32_t sceneLimit,
                                                               std::string *out) const
{
    std::vector<SoftwareRayQueryMetalSceneRange> ranges;
    ranges.reserve(mBindings.size());
    for (const Binding &binding : mBindings)
        ranges.push_back({binding.first, binding.count});
    return BuildSoftwareRayQueryMetalResourceSource(std::move(ranges), sceneLimit, out);
}

TIntermTyped *BuildSoftwareRayQueryScene(TIntermTyped *expression,
                                         const SoftwareRayQuerySceneParameters &parameters)
{
    TIntermTyped *result = BuildScene(expression, parameters);
    if (result)
        result->setLine(expression->getLine());
    return result;
}
}  // namespace sh
