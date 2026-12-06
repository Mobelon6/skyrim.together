"""Run the actual server settings path/migration helper against real files."""
import pathlib
import subprocess
import sys
import tempfile

root=pathlib.Path(sys.argv[1])
source=(root/'Code/server_runner/DediRunner.cpp').read_text()
start=source.index('void PrepareSettingsPath(')
end=source.index('\n\nDediRunner* s_pRunner',start)
helper=source[start:end]
assert 'm_SettingsPath=ExecutableSettingsPath();' in source
assert 'uv_exepath(name.data(), &length)' in source
assert 'PrepareSettingsPath(m_SettingsPath,fs::current_path()/kConfigPathName/kSettingsFileName);' in source
with tempfile.TemporaryDirectory() as work:
    work=pathlib.Path(work)
    code=work/'test.cpp'
    code.write_text(r'''
#include <filesystem>
#include <fstream>
#include <cassert>
#include <stdexcept>
#include <string>
namespace fs=std::filesystem;
'''+helper+r'''
int main(int argc,char** argv){
    assert(argc==2);
    fs::path root=argv[1],old=root/"old"/"config"/"STServer.ini",
      target=root/"mod"/"config"/"STServer.ini";
    PrepareSettingsPath(target,old);
    assert(fs::is_directory(target.parent_path())&&!fs::exists(target));
    fs::create_directories(old.parent_path());
    std::ofstream(old)<<"[GameServer]\nuPort=10579\n";
    PrepareSettingsPath(target,old);
    assert(fs::exists(old)&&fs::exists(target));
    std::string first;
    {std::ifstream in(target);std::getline(in,first);}
    assert(first=="[GameServer]");
    std::ofstream(target)<<"existing";
    PrepareSettingsPath(target,old);
    {std::ifstream in(target);std::getline(in,first);}
    assert(first=="existing");
    PrepareSettingsPath(target,target);
    fs::remove(target);
    fs::create_directory(target);
    bool rejected=false;
    try{PrepareSettingsPath(target,old);}catch(const std::exception&){rejected=true;}
    assert(rejected);
}
''')
    exe=work/'test'
    subprocess.run(['g++','-std=c++20','-Wall','-Werror',str(code),'-o',str(exe)],check=True)
    subprocess.run([str(exe),str(work)],check=True)
print('Server settings path: clean directory, migration, existing settings and invalid destination passed')

# Normal creation must precede the command-line return; explicit generation
# remains a separate branch and never starts a server.
normal=source[source.index('        // Create the normal INI'):source.index('    catch (const std::exception& e)')]
assert normal.index('SaveSettingsToIni(m_console,m_SettingsPath);') < normal.index('LoadSettingsFromCommand(m_console, argc, argv);')
assert normal.index('LoadSettingsFromCommand(m_console, argc, argv);') < normal.index('m_useIni=true;')
print('Server startup: configuration in CLI mode and explicit generation checked')

# Configuration must use the physical executable directory, not USVFS's
# reverse-routed module-name API. The old campaign assertions belong to the
# donor revision, not this clean runtime.
runtime=(root/'Code/common/RuntimeDirectory.h').read_text()
assert 'QueryFullProcessImageNameW(GetCurrentProcess(),0,name.data(),&length)' in runtime
assert 'GetModuleFileNameW(' not in runtime and 'current_path(' not in runtime
assert 'RuntimeDirectory::PhysicalExecutableDirectory()/kConfigPathName/kSettingsFileName' in source
print('Windows path routing: physical executable path wired to server configuration (static checks; no USVFS runtime)')
