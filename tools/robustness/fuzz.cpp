// Damaged files (docs/v2/ROBUSTNESS.md): samples cut short and altered at random, each
// opened, drawn, described, posed and handed to Blender as a shell does it. Built against
// a core with -fsanitize=address,undefined; every finding ends the run.
//   fuzz <seconds> <seed> <largest sample, bytes> <files...>
// With 0 seconds every file is taken once as it is: a finding again.
// The last input stays in the temporary folder.
#include <cmath>
#include <string>
#include <ctime>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <vector>
#include "dmc_reader.h"
static void run(const char* name,const std::vector<unsigned char>& b,bool deep){
  dmc_open_result r=dmc_open(name,b.data(),b.size()); dmc_string_free(r.title); if(!r.session)return;
  dmc_view v{}; dmc_view_reset(&v); v.motion_frame=NAN; std::vector<unsigned char> px(96*96*4);
  dmc_render(r.session,96,96,&v,px.data(),px.size());
  dmc_string_free(dmc_info_text(r.session,name,0,nullptr,nullptr,0)); dmc_string_free(dmc_preflight(r.session,true)); dmc_string_free(dmc_about_line(r.session,name));
  dmc_string_free(dmc_load_library_motion(r.session,0)); v.motion_frame=3; dmc_render(r.session,96,96,&v,px.data(),px.size());
  if(deep){ dmc_handoff_free(dmc_blender_make(r.session,name,NAN));
    for(size_t i=0;i<dmc_child_count(r.session)&&i<40;++i){ dmc_session* c=dmc_open_child(r.session,i); if(!c)continue; dmc_render(c,96,96,&v,px.data(),px.size()); dmc_string_free(dmc_info_text(c,"c",0,nullptr,nullptr,0)); dmc_close(c);} }
  dmc_close(r.session);
}
int main(int c,char**a){ // seconds seed maxbytes files...
  std::mt19937 rng(atoi(a[2])); size_t most=strtoull(a[3],0,10); struct F{std::string n;std::vector<unsigned char>b;}; std::vector<F> f;
  for(int i=4;i<c;++i){std::ifstream in(a[i],std::ios::binary);std::vector<unsigned char>b((std::istreambuf_iterator<char>(in)),{}); if(b.size()&&b.size()<=most)f.push_back({std::filesystem::path(a[i]).filename().string(),b});}
  if(atoi(a[1])==0){ for(auto& s:f){ run(s.n.c_str(),s.b,true); printf("%s: ok\n",s.n.c_str()); } return 0; }
  time_t end=time(0)+atoi(a[1]); long n=0;
  while(time(0)<end){ auto& s=f[rng()%f.size()]; auto b=s.b; int k=rng()%4;
    if(k==0) b.resize(rng()%b.size());
    else { int m=1+rng()%12; for(int i=0;i<m;++i){ size_t at= rng()%3? rng()%std::min<size_t>(b.size(),4096): rng()%b.size(); unsigned char vals[]={0,255,127,128,1}; if(k==1)b[at]=rng(); else if(k==2)b[at]=vals[rng()%5]; else {at&=~size_t(3); if(at+4<=b.size()){unsigned w[]={0xffffffff,0x7fffffff,0x80000000,(unsigned)b.size(),rng(),0x7fc00000,0x10000};memcpy(&b[at],&w[rng()%7],4);}}}}
    { std::ofstream(std::filesystem::temp_directory_path()/("damaged_"+std::string(a[2])),std::ios::binary).write((char*)b.data(),b.size()); std::ofstream(std::filesystem::temp_directory_path()/("damaged_name_"+std::string(a[2])))<<s.n; }
    run(s.n.c_str(),b,rng()%3==0); ++n; }
  printf("seed %s: %ld files, %zu samples\n",a[2],n,f.size()); }
