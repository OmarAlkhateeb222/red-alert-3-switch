#pragma once

#include <array>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <string_view>
#include <string>
#include <vector>

namespace suite {
#ifdef RA3_EFFECT_TEST
inline constexpr char appName[]="RA3 Depth Test",folderName[]="ra3-depth-test";
inline constexpr char heading[]="RA3    /    DEPTH TEST    /    " RA3_TEST_VERSION;
#elif defined(RA3_RENDERER_TEST)
inline constexpr char appName[]="RA3 Renderer Test",folderName[]="ra3-renderer-test";
inline constexpr char heading[]="RA3    /    RENDERER TEST    /    " RA3_TEST_VERSION;
#else
inline constexpr char appName[]="RA3 Test Suite",folderName[]="ra3-test-suite";
inline constexpr char heading[]="RA3    /    SWITCH TEST SUITE    /    " RA3_TEST_VERSION;
#endif
// Recovery needs no GPU context. Inspect only this suite's newest report.
inline std::string previousStep(const std::string& folder) {
  DIR* dir=opendir(folder.c_str());
  if (!dir) return "No report folder.";
  std::string newest;
  while (auto* item=readdir(dir)) {
    const std::string name=item->d_name;
    if (name.size()<9 || name.size()>29 || !name.starts_with("run-") || !name.ends_with(".txt") ||
        name.find_first_not_of("0123456789",4)!=name.size()-4) continue;
    if (name.size()>newest.size() || (name.size()==newest.size() && name>newest)) newest=name;
  }
  closedir(dir);
  if (newest.empty()) return "No saved report.";
  FILE* file=std::fopen((folder+"/"+newest).c_str(),"r");
  if (!file) return "Cannot open "+newest;
  char line[192];
  std::string last,first;
  for (int i=0;i<256 && std::fgets(line,sizeof(line),file);++i) {
    line[std::strcspn(line,"\r\n")]=0;
    if (i==0 && !std::string_view(line).starts_with(appName)) break;
    last=line;
    if (first.empty() && last.starts_with("FAIL ")) first=last;
  }
  std::fclose(file);
  return newest+"\n"+last.substr(0,96)+(first.empty() ? "" : "\n"+first.substr(0,90));
}
enum Group { Menu, Bindings, Transfer, Direct, Replay, Textures, Reuse, Copies,
             Scaling, Filtering, Composite, Display, Count };
inline constexpr const char* labels[Count]={
#ifdef RA3_RENDERER_TEST
  "Menu and input logic","Shader catalog","Renderer startup","Draw state, alpha and depth",
  "Xbox packet replay","Tiled and BC textures","Repeated frames","Xbox framebuffer copies",
  "540p / 720p / 1080p","Front buffer updates","Menu over picture","Display buffers"};
#else
  "Menu and input logic","Shader bindings","GPU readback","Indexed draws",
  "Xbox packets","Tiled and BC textures","Buffer reuse","Framebuffer copies",
  "540p / 720p / 1080p","Edge filtering","Overlay blending","Display buffers"};
#endif
struct GroupResult { unsigned passed=0,failed=0,skipped=0; };
struct Report {
  std::array<GroupResult,Count> groups{};
  std::vector<std::string> issues;
  std::string current="Starting",filename;
  FILE* file=nullptr;
  unsigned passed=0, failed=0, skipped=0, selected=0;
  bool done=false, saved=false, pattern=false, layers=false, scene=false;
  Report()=default;
  Report(const Report&)=delete;
  Report& operator=(const Report&)=delete;
  ~Report() { if (file) std::fclose(file); }

  void log(const std::string& line) {
    if (file && (std::fprintf(file,"%s\n",line.c_str())<0 || std::fflush(file)!=0)) {
      std::fclose(file);
      file=nullptr;
    }
  }
  void start(const std::string& folder) {
    // Preserve previous runs, including a partial log from an interrupted test.
    const auto tick=std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    for (int i=0;i<10 && !file;++i) {
      filename="run-"+std::to_string(tick+i)+".txt";
      file=std::fopen((folder+"/"+filename).c_str(),"wx");
    }
    log(std::string(appName)+" " RA3_TEST_VERSION " | test texture | 1280x720 display");
  }
  template<class Test>
  bool run(Group group,const std::string& name,bool ready,Test test) {
    auto& g=groups[group];
    current=name;
    if (!ready) {
      ++skipped;
      ++g.skipped;
      log("SKIP "+name+" | prerequisite unavailable");
      return false;
    }
    log("BEGIN "+name);
    const auto problem=test();
    if (!problem.empty()) {
      ++failed;
      ++g.failed;
      issues.push_back(name+" / "+problem);
      log("FAIL "+issues.back());
      return false;
    }
    ++passed;
    ++g.passed;
    log("PASS "+name);
    return true;
  }
  bool good() const {
    if (!done || failed || skipped) return false;
    for (const auto& g:groups) if (!g.passed) return false;
    return true;
  }
  std::string totals() const {
    return std::to_string(passed)+" passed     "+std::to_string(failed)+" failed     "+
           std::to_string(skipped)+" skipped";
  }
  void finish() {
    done=true;
    for (int i=0;i<Count;++i) {
      const auto g=groups[i];
      if (!g.passed && !g.failed && !g.skipped) {
        ++skipped;
        ++groups[i].skipped;
        log(std::string("SKIP ")+labels[i]+" | did not run");
      }
    }
    log((good() ? "PASS " : "INCOMPLETE ")+totals());
    if (file) {
      saved=std::fclose(file)==0;
      file=nullptr;
    }
  }
  template<class Rect,class Text>
  void paint(Rect rect,Text text) const {
    constexpr unsigned mint=0x76e8c8, white=0xf2f7fa, muted=0xb7cbd4, amber=0xffcd78, red=0xff897b;
    const auto accent=!done || good() ? mint : amber;
    rect(48,32,1184,656,0x071620,252);
    rect(48,32,1184,5,accent);
    text(96,89,23,620,muted,heading);
#ifdef RA3_EFFECT_TEST
    text(1180,89,21,360,muted,"BOOT + 2D + TRACK SHADERS",2);
#else
    text(1180,89,21,360,muted,"SYNTHETIC GRAPHICS",2);
#endif
    text(94,157,48,530,accent,!done ? "Running checks" : good() ? "PASS" : "Check results");
    text(1180,151,26,600,white,totals(),2);
    for (int i=0;i<Count;++i) {
      const auto g=groups[i];
      int x=96+(i/6)*562, y=211+(i%6)*49;
      const auto color=g.failed ? red : g.skipped ? amber : g.passed ? mint : muted;
      const auto status=g.failed ? "FAIL" : g.skipped ? "SKIP" : g.passed ? "PASS" : "...";
      rect(x,y-26,4,27,color);
      text(x+18,y-4,23,373,white,labels[i]);
      text(x+508,y-4,21,112,color,status,2);
      rect(x,y+11,510,1,0x29414c);
    }
    if (!done) text(96,534,25,1085,white,current);
    else if (!issues.empty()) {
      text(96,531,23,1080,red,std::to_string(selected+1)+"/"+std::to_string(issues.size())+"    "+issues[selected]);
    } else text(96,531,24,1080,accent,good() ? "Automated checks complete. Photograph this screen." :
                                                    "Some checks were skipped. Photograph this screen.");
    if (done) {
#ifdef __SWITCH__
      text(96,576,20,1084,muted,saved ? std::string("SD     /switch/")+folderName+"/"+filename :
           "No SD report saved. Use a photo of this screen.");
#else
      text(96,576,20,1084,muted,"Desktop OpenGL check. Switch hardware verification is separate.");
#endif
      rect(96,600,1080,1,0x385360);
      text(96,648,23,1084,white,std::string(scene ? "Y   3D yard       " : "")+
           (pattern ? "B   Pattern       " : "")+
           (layers ? "A   2D panels       " : "")+
           (issues.size()>1 ? "L / R   Review errors       " : "")+"ZL + ZR   Exit");
    }
  }
};
inline Report* panel=nullptr;
}  // namespace suite
