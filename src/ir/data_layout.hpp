#pragma once

#include "ir.hpp"

#include <algorithm>

struct IRStorageLayout{
    std::uint64_t size;
    std::uint32_t alignment;
};

namespace ir_layout_detail{
inline std::uint64_t alignUp(std::uint64_t size, std::uint32_t alignment){
    return (size + alignment - 1) / alignment * alignment;
}

inline std::uint64_t placeField(IRStorageLayout &structure, IRStorageLayout field){
    const auto offset = alignUp(structure.size, field.alignment);
    structure.size = offset + field.size;
    structure.alignment = std::max(structure.alignment, field.alignment);
    return offset;
}
}

inline IRStorageLayout storageLayout(const IRType &type){
    switch(type.kind()){
        case IRType::Unit: return {0, 1};
        case IRType::I1: return {1, 1};
        case IRType::I32: case IRType::Ptr: return {4, 4};
        case IRType::Array:{
            const auto element = storageLayout(type.elementType());
            return {element.size * type.length(), element.alignment};
        }
        case IRType::Struct:{
            IRStorageLayout result{0, 1};
            for(const auto &field : type.structure()->fields){
                ir_layout_detail::placeField(result, storageLayout(field));
            }
            result.size = ir_layout_detail::alignUp(result.size, result.alignment);
            return result;
        }
        case IRType::Void: throw std::logic_error("void has no storage layout");
    }
    throw std::logic_error("unknown IR storage type");
}

inline std::uint64_t structFieldOffset(const IRStruct &structure, std::size_t fieldIndex){
    const auto &field = structure.fields.at(fieldIndex);
    IRStorageLayout prefix{0, 1};
    for(std::size_t index = 0; index < fieldIndex; ++index){
        ir_layout_detail::placeField(prefix, storageLayout(structure.fields[index]));
    }
    return ir_layout_detail::placeField(prefix, storageLayout(field));
}
