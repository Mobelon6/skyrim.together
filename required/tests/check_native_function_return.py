"""Check the real custom Papyrus virtual return-type adapter against the native out-buffer ABI."""
from pathlib import Path
import re
import subprocess
import sys
import tempfile

root=Path(sys.argv[1])/"Code/client/Games/Skyrim/Misc"
header=(root/"BSScript.h").read_text(encoding="utf-8")
source=(root/"BSScript.cpp").read_text(encoding="utf-8")
# Extract both actual declarations and the implementation; the old reference
# return cannot satisfy the native caller's explicit out-buffer signature.
base=re.search(r"virtual [^\n;]+ GetReturnType\([^\n]*\) = 0;",header)
derived=re.search(r"(?m)^\s+([^\n;]+ GetReturnType\([^\n]*\) override;)",header)
body=re.search(r"(?m)^BSScript::Variable::Type[^\n]+ BSScript::NativeFunctionBase::GetReturnType\([^\n]*\)\n\{[^}]+\}",source)
assert base and derived and body
fixture=r"""
#include <cassert>
#include <cstdint>
#include <type_traits>
struct BSScript {
 struct Variable {enum Type:uint64_t{kBoolean=5,kInteger=3};};
 struct IFunction {virtual ~IFunction()=default;
""" + base.group(0) + r"""
 };
 struct NativeFunctionBase:IFunction {
  Variable::Type returnType=Variable::kBoolean;
""" + derived.group(1).strip() + r"""
 };
};
""" + body.group(0) + r"""
int main() {
 using Type=BSScript::Variable::Type;
 using Interface=BSScript::IFunction;
 static_assert(sizeof(Type)==8);
 static_assert(std::is_same_v<decltype(&Interface::GetReturnType),Type*(Interface::*)(Type*)>);
 BSScript::NativeFunctionBase native;
 Interface* fn=&native;
 struct {uint64_t before=0x1234;Type result=Type::kInteger;uint64_t after=0x5678;} out;
 assert(fn->GetReturnType(&out.result)==&out.result);
 assert(out.result==Type::kBoolean && out.before==0x1234 && out.after==0x5678);
 out.result=Type::kInteger;
 assert(native.returnType==Type::kBoolean);
 native.returnType=Type::kInteger;
 Type other=Type::kBoolean;
 assert(fn->GetReturnType(&other)==&other && other==Type::kInteger);
 assert(out.result==Type::kInteger);
}
"""
with tempfile.TemporaryDirectory() as d:
    src=Path(d)/"abi.cpp";src.write_text(fixture,encoding="utf-8")
    exe=Path(d)/"abi"
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-fsanitize=undefined",str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
print("PASS custom Papyrus GetReturnType uses caller-owned storage for Boolean and Integer")
