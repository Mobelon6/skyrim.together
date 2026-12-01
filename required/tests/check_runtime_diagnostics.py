"""Exercise real diagnostic recorder, without Skyrim or a mock recorder."""
from pathlib import Path
import tempfile, subprocess, sys
root=Path(sys.argv[1])/"Code"
with tempfile.TemporaryDirectory() as tmp:
    src=Path(tmp)/"test.cpp"
    src.write_text(r'''
#include <Services/DiagnosticSession.h>
#include <Services/DiagnosticPlan.h>
#include <cassert>
#include <iterator>
int main(int argc,char** argv){
 using namespace RuntimeDiagnostics;
 GuidedPlan plan;
 assert(plan.Current()->Id=="REC-01"&&!plan.Finish(4));
 assert(plan.Begin()&&!plan.Begin()&&plan.Finish(4));
 assert(plan.Current()->Id=="LOOT-01"&&!plan.Finish(5));
 assert(plan.Finish(6)&&plan.Position()==2);
 for(;!plan.Finished();)assert(plan.Begin()&&plan.Finish(5));
 assert(!plan.Begin()&&!plan.Finish(6)&&plan.Position()==Plan.size());
 plan.Reset();assert(plan.Position()==0&&!plan.Active());
 for(size_t i=0;i<Plan.size();++i)for(size_t j=i+1;j<Plan.size();++j)assert(Plan[i].Id!=Plan[j].Id);
 Session s;
 assert(!s.Running());s.Record("ignored","secret");
 assert(!Relevant("connect secret")&&!Relevant("password")&&Relevant("STM drop relay: token 17"));
 assert(s.Start("relative","build").empty());
 const auto path=s.Start(std::filesystem::path(argv[1])/"Diagnostics","build");
 assert(!path.empty()&&s.Running()&&std::filesystem::is_regular_file(path));
 assert(s.Start(path.parent_path(),"build").empty());
 std::thread a([&]{s.Record("native","STM drop relay: token 17");});
 std::thread b([&]{s.Record("plugin_before","full 1 test.esm");});
 a.join();b.join();s.Record("test","line\nnext\tfield");
 assert(s.Stop()&&!s.Running());
 s.Record("ignored","secret");
 std::ifstream in(path);std::string data((std::istreambuf_iterator<char>(in)),{});
 assert(data.find("BEGIN")!=std::string::npos&&data.find("END\tlost=0;io_error=0")!=std::string::npos);
 assert(data.find("token 17")!=std::string::npos&&data.find("line next field")!=std::string::npos);
 assert(data.find("secret")==std::string::npos);
 const auto second=s.Start(std::filesystem::path(argv[1])/"Diagnostics","build2");
 assert(second!=path&&!second.empty()&&s.Stop());
 std::ofstream blocked(std::filesystem::path(argv[1])/"blocked");blocked<<"file";blocked.close();
 assert(s.Start(std::filesystem::path(argv[1])/"blocked","build").empty());
}
''')
    exe=Path(tmp)/"test"
    subprocess.run(["g++","-std=c++20","-pthread","-Wall","-Wextra","-Werror","-Wno-unused-parameter","-I",str(root/"client"),str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe),tmp],check=True)
print("PASS opt-in runtime recorder, concurrent capture, file creation and failure, completion marker")
