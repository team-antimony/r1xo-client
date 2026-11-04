"""Inject r1-mod.dll into the running QA client: python inject.py [dll]"""
import sys, frida
from pathlib import Path

dll = Path(sys.argv[1] if len(sys.argv) > 1 else Path(__file__).resolve().parents[2] / 'build' / 'bin' / 'Win32' / 'Release' / 'r1-mod.dll')
dev = frida.get_local_device()
pid = next(p.pid for p in dev.enumerate_processes() if 'codomp_client_shipretail' in p.name.lower())
sess = dev.attach(pid)
sc = sess.create_script(r'''
const LoadLibraryA = new NativeFunction(Process.getModuleByName('kernel32.dll').getExportByName('LoadLibraryA'), 'pointer', ['pointer']);
rpc.exports = { load(path) { return LoadLibraryA(Memory.allocAnsiString(path)).toString(); } };
''')
sc.load()
print('LoadLibrary ->', sc.exports_sync.load(str(dll)))
sess.detach()
