#pragma once
#include <string>
#include <cstring>
#include <cstdint>
namespace provision {
struct Profile { char ssid[33]{}; char pass[65]{}; };
inline void wipe(void* p, size_t n) {
  volatile unsigned char* b=static_cast<volatile unsigned char*>(p); while(n--) *b++=0;
}
inline bool clean(const std::string& s) {
  for(unsigned char c:s) if(c<32 || c==127) return false;
  return true;
}
inline bool hex(unsigned char c){
  return (c>='0'&&c<='9')||(c>='a'&&c<='f')||(c>='A'&&c<='F');
}
inline bool profile(const std::string& s,const std::string& p,Profile& out) {
  if(s.empty()||s.size()>32||!clean(s)||!clean(p)) return false;
  if(!p.empty()){
    if(p.size()<8||p.size()>64) return false;
    for(unsigned char c:p) if((p.size()==64&&!hex(c))||(p.size()<64&&c>126)) return false;
  }
  out=Profile{}; std::memcpy(out.ssid,s.data(),s.size()); std::memcpy(out.pass,p.data(),p.size()); return true;
}
inline int index(const std::string& s,int limit) {
  if(s.empty()||s.size()>2) return -1;
  int n=0; for(char c:s){if(c<'0'||c>'9')return -1; n=n*10+c-'0';}
  return n>=1&&n<=limit?n-1:-1;
}
inline bool fields(const std::string& s,std::string& first,std::string& second) {
  unsigned field=0;
  for(size_t i=0;i<s.size();++i){
    char c=s[i];
    if(c=='~'){
      if(++i==s.size()||(s[i]!='~'&&s[i]!='|'))return false;
      c=s[i];
    }else if(c=='|'){
      if(++field==2)return i+1==s.size();
      continue;
    }
    (field?second:first)+=c;
  }
  return false;
}
// Standard WIFI:T:...;S:...;P:...;; syntax. Preserve escaped ; : \ and spaces.
inline bool qr(const std::string& s,Profile& out) {
  if(s.compare(0,5,"WIFI:")!=0||s.size()>235)return false;
  std::string data[3]; bool seen[3]={}; size_t i=5;
  bool ended=false;
  while(i<s.size()) {
    if(s[i]==';'){ended=++i==s.size();break;}
    size_t start=i;
    while(i<s.size()&&s[i]!=':'&&s[i]!=';'&&s[i]!='\\')++i;
    if(i==s.size()||s[i]!=':'||i==start)return false;
    std::string key=s.substr(start,i-start);++i;
    std::string value; bool sep=false;
    while(i<s.size()) {
      char c=s[i++];
      if(c=='\\'){if(i==s.size())return false;value+=s[i++];}
      else if(c==';'){sep=true;break;}
      else value+=c;
    }
    if(!sep)return false;
    int slot=key=="S"?0:key=="P"?1:key=="T"?2:-1;
    if(slot>=0){if(seen[slot])return false;seen[slot]=true;data[slot]=value;}
    if(key=="E"||key=="I"||key=="A"||key=="PH2")return false;
  }
  if(!ended||!seen[0])return false;
  if(data[2]=="nopass") return data[1].empty()&&profile(data[0],"",out);
  if(data[2]=="WPA"||data[2]=="WPA2"||!seen[2])return !data[1].empty()&&profile(data[0],data[1],out);
  return false;
}
} // namespace provision
