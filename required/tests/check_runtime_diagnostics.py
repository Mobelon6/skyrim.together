"""Exercise the actual independent asynchronous recorder."""
from pathlib import Path
import tempfile, subprocess, sys
root=Path(sys.argv[1])/"Code"
with tempfile.TemporaryDirectory() as tmp:
    src=Path(tmp)/"test.cpp"
    src.write_text(r'''
#include <DiagnosticSession.h>
#include <cassert>
#include <iterator>
int main(int argc,char** argv){
 using namespace RuntimeDiagnostics;
 const auto root=std::filesystem::path(argv[1]);
 Session s;
 assert(!s.Accepting());
 s.Record("ignored","secret");
 assert(!Relevant("connect secret")&&!Relevant("password")&&Relevant("STM drop 17: native count differs"));
 assert(!s.Start("relative","client","build"));
 const auto marker=root/"BUILD-REVISION.txt";
 {std::ofstream f(marker);f<<"0123456789abcdef0123456789abcdef01234567\n";}
 const auto id=s.Start(root/"Diagnostics","client","build",marker);
 assert(id&&s.Accepting()&&s.Id()==id);
 assert(!s.Start(root/"Diagnostics","client","build2"));
 std::thread a([&]{s.Record("native","STM drop 17: native count differs");});
 std::thread b([&]{s.Record("server_link","player=2 client_capture=17 server_capture=99");});
 a.join();b.join();s.Record("test","line\nnext\tfield");
 s.Stop();s.Wait();
 assert(s.GetState()==State::Complete);
 const auto path=s.Path();
 s.Record("ignored","secret");
 std::ifstream in(path);std::string data((std::istreambuf_iterator<char>(in)),{});
 assert(data.find("schema=3;role=client")!=std::string::npos);
 assert(data.find("source_revision=0123456789abcdef0123456789abcdef01234567")!=std::string::npos);
 assert(data.find("END\tlost=0;io_error=0")!=std::string::npos);
 assert(data.find("server_capture=99")!=std::string::npos&&data.find("line next field")!=std::string::npos);
 assert(data.find("secret")==std::string::npos);
 const auto second=s.Start(root/"Diagnostics","server","build2");
 assert(second&&second!=id);
 s.Record("participant_join","player=1 client_capture=17");
 s.Stop();s.Wait();assert(s.Path()!=path&&s.GetState()==State::Complete);
 std::ofstream blocked(root/"blocked");blocked<<"file";blocked.close();
 assert(s.Start(root/"blocked"/"Diagnostics","client","build"));
 s.Stop();s.Wait();assert(s.GetState()==State::Failed);
}
''')
    exe=Path(tmp)/"test"
    subprocess.run(["g++","-std=c++20","-pthread","-Wall","-Wextra","-Werror","-Wno-unused-parameter","-I",str(root/"common"),str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe),tmp],check=True)
print("PASS async opt-in diagnostics, concurrent record, correlation, completion, restart and disk failure")
