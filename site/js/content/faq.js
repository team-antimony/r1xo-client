/**
 * Frequently Asked Questions.
 * High-level user questions only; operational and technical reference lives in docs.js.
 */

export const FAQ_ITEMS = [
  {
    id: "builds",
    q: "Which Call of Duty: Online build is supported?",
    a: "<strong>3.19.26.22</strong> (retail, file version <code>1649370</code>) is the supported target for the r1xo launcher and full feature set. <code>r1xo.dll</code> still retains legacy detection for unpacked 3.3.3.3 QA clients when injected manually. Other builds are not supported."
  },
  {
    id: "game-files",
    q: "Does r1xo include game files?",
    a: "No. Neither the client nor the server repository distributes copyrighted Activision or Tencent game files, fastfiles, or decryption keys. You must supply your own installation."
  },
  {
    id: "linux",
    q: "Does r1xo work on Linux or Steam Deck?",
    a: "Yes. The launcher uses plain Win32 UI with no administrator elevation required and runs under Proton, Lutris, or Wine. See the <a href=\"./install.html\">Install Guide</a> for running the local backend natively on Linux."
  },
  {
    id: "antivirus",
    q: "Windows Defender or my antivirus flagged the client DLLs.",
    a: "Expected false positive for an unsigned Win32 proxy DLL. Exclude your r1xo directory or build directly from source via <code>build.bat</code>."
  },
  {
    id: "hosting",
    q: "Can I host my own matches or dedicated server?",
    a: "Yes. Starting a Custom Game room in-game can automatically spin up a local match server, or you can run a public dedicated server and list it on a master. See <a href=\"./docs.html#servers\">Servers &amp; Hosting</a> in the documentation."
  }
];
