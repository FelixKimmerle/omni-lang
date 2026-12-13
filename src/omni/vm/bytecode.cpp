#include "vm/bytecode.hpp"

namespace omni {

namespace {
constexpr BuiltinInfo kBuiltins[] = {
    {"print", Builtin::Print, -1}, {"write", Builtin::Write, -1}, {"putc", Builtin::Putc, 1},
    {"getc", Builtin::Getc, 0},    {"array", Builtin::Array, 2},  {"len", Builtin::Len, 1},
    {"pow", Builtin::Pow, 2},      {"table", Builtin::Table, 0},  {"keys", Builtin::Keys, 1},
    {"str", Builtin::Str, 1},      {"type", Builtin::Type, 1},    {"list", Builtin::List, -1},
    {"push", Builtin::Push, 2},    {"error", Builtin::Error, 1},
    {"manual", Builtin::Manual, 1},  {"free", Builtin::Free, 1},   {"copy", Builtin::Copy, 1},
};
}  // namespace

const BuiltinInfo* find_builtin(std::string_view name)
{
    for (const BuiltinInfo& info : kBuiltins) {
        if (info.name == name) return &info;
    }
    return nullptr;
}

std::string_view builtin_name(Builtin id)
{
    for (const BuiltinInfo& info : kBuiltins) {
        if (info.id == id) return info.name;
    }
    return "?";
}

const char* opcode_name(OpCode op)
{
    switch (op) {
    case OpCode::Const: return "Const";
    case OpCode::LoadLocal: return "LoadLocal";
    case OpCode::StoreLocal: return "StoreLocal";
    case OpCode::NewCell: return "NewCell";
    case OpCode::LoadCell: return "LoadCell";
    case OpCode::StoreCell: return "StoreCell";
    case OpCode::LoadCapture: return "LoadCapture";
    case OpCode::StoreCapture: return "StoreCapture";
    case OpCode::LoadGlobal: return "LoadGlobal";
    case OpCode::StoreGlobal: return "StoreGlobal";
    case OpCode::LoadBuiltin: return "LoadBuiltin";
    case OpCode::Pop: return "Pop";
    case OpCode::Dup: return "Dup";
    case OpCode::Add: return "Add";
    case OpCode::Sub: return "Sub";
    case OpCode::Mul: return "Mul";
    case OpCode::Div: return "Div";
    case OpCode::Mod: return "Mod";
    case OpCode::Equal: return "Equal";
    case OpCode::NotEqual: return "NotEqual";
    case OpCode::Less: return "Less";
    case OpCode::LessEqual: return "LessEqual";
    case OpCode::Greater: return "Greater";
    case OpCode::GreaterEqual: return "GreaterEqual";
    case OpCode::Negate: return "Negate";
    case OpCode::Not: return "Not";
    case OpCode::Jump: return "Jump";
    case OpCode::JumpIfFalse: return "JumpIfFalse";
    case OpCode::JumpIfTrue: return "JumpIfTrue";
    case OpCode::IndexGet: return "IndexGet";
    case OpCode::IndexSet: return "IndexSet";
    case OpCode::AddressLocal: return "AddressLocal";
    case OpCode::AddressCapture: return "AddressCapture";
    case OpCode::AddressIndex: return "AddressIndex";
    case OpCode::Load: return "Load";
    case OpCode::Store: return "Store";
    case OpCode::CallBuiltin: return "CallBuiltin";
    case OpCode::MakeClosure: return "MakeClosure";
    case OpCode::Call: return "Call";
    case OpCode::Return: return "Return";
    case OpCode::Halt: return "Halt";
    }
    return "?";
}

std::string Chunk::disassemble() const
{
    std::string out;
    for (std::size_t f = 0; f < functions.size(); ++f) {
        const FunctionProto& fn = *functions[f];
        out += "function " + std::to_string(f) + ": " + fn.name + " (" + std::to_string(fn.arity) + " parameters";
        for (std::size_t c = 0; c < fn.captures.size(); ++c) {
            out += c == 0 ? "; captures " : ", ";
            out += fn.captures[c].name;
        }
        out += ")\n";
        for (std::size_t i = 0; i < fn.code.size(); ++i) {
            const Instruction& ins = fn.code[i];
            std::string index = std::to_string(i);
            std::string line = std::string(index.size() < 5 ? 5 - index.size() : 0, ' ') + index + "  " + opcode_name(ins.op);
            const auto slot = static_cast<std::size_t>(ins.a);
            switch (ins.op) {
            case OpCode::Const: {
                const Value& v = fn.constants[slot];
                line += " " + (v.is_string() ? "\"" + v.as_string() + "\"" : v.to_display());
                break;
            }
            case OpCode::LoadLocal:
            case OpCode::StoreLocal:
            case OpCode::NewCell:
            case OpCode::LoadCell:
            case OpCode::StoreCell:
            case OpCode::AddressLocal:
                line += " " + fn.local_names[slot] + " (slot " + std::to_string(ins.a) + ")";
                break;
            case OpCode::LoadCapture:
            case OpCode::StoreCapture:
            case OpCode::AddressCapture:
                line += " " + fn.captures[slot].name + " (capture " + std::to_string(ins.a) + ")";
                break;
            case OpCode::LoadGlobal:
            case OpCode::StoreGlobal:
                line += " " + fn.constants[slot].as_string();
                break;
            case OpCode::LoadBuiltin:
                line += " " + std::string(builtin_name(static_cast<Builtin>(ins.a)));
                break;
            case OpCode::Jump:
            case OpCode::JumpIfFalse:
            case OpCode::JumpIfTrue:
                line += " -> " + std::to_string(ins.a);
                break;
            case OpCode::CallBuiltin:
                line += " " + std::string(builtin_name(static_cast<Builtin>(ins.a))) + "/" + std::to_string(ins.b);
                break;
            case OpCode::MakeClosure:
                line += " function " + std::to_string(ins.a);
                break;
            case OpCode::Call:
                line += " with " + std::to_string(ins.a) + " argument(s)";
                break;
            default:
                break;
            }
            out += line + "\n";
        }
    }
    return out;
}

}  // namespace omni
