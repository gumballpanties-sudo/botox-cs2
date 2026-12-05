#pragma once
// Mori solace_port/edgesurf_search.h verbatim: advanced head surf picks the head surf or the texturebug seam solver per cmd
#include <algorithm>
#include <limits>
namespace edgesurf_search {
enum class Controller:unsigned {none,head,texture};
// Ranking describes validated results, never feature ownership alone. A native
// catch/continuation outranks an approach or previously validated recovery.
struct Candidate {bool owns{};int quality{},catch_in=(std::numeric_limits<int>::max)();};
inline bool better(const Candidate& a,Controller owner,const Candidate& b,Controller other,Controller preferred){
 if(!a.owns)return false;if(!b.owns)return true;
 if(a.quality!=b.quality)return a.quality>b.quality;
 if(a.catch_in!=b.catch_in)return a.catch_in<b.catch_in;
 if(owner==preferred||other==preferred)return owner==preferred;
 return owner==Controller::head;
}
struct Budget {
 unsigned actor{},command{};double used{},limit=9.;bool active{};
 void begin(unsigned id,unsigned number,double allowance){if(!active||id!=actor||number!=command){actor=id;command=number;used=0;}limit=allowance;active=true;}
 double remaining()const{return (std::max)(0.,limit-used);}
};
// Give a warm continuation first opportunity; otherwise rotate acquisition.
// Reserve comparison work for the other family. Only a CURRENT validated
// continuation (quality3) or Rise Bug (quality4) can skip further acquisition.
template<class Head,class Seam,class Clock>
Controller choose(bool advanced,Budget& budget,Controller preferred,Head&& head,Seam&& seam,Clock&& clock){
 if(!advanced)return head(1e30).owns?Controller::head:Controller::none;
 if(budget.remaining()<.5)return Controller::none;
 const Controller first=preferred==Controller::none?((budget.command&1)?Controller::texture:Controller::head):preferred;
 Candidate h,t;
 const auto evaluate=[&](Controller owner,double allowance){
  const auto began=clock();auto result=owner==Controller::head?head(allowance):seam(allowance);
  budget.used+=(std::max)(0.,clock()-began);if(owner==Controller::head)h=result;else t=result;return result;
 };
 const double reserve=(std::min)(1.,budget.remaining()*.25);
 const auto initial=evaluate(first,(std::max)(.5,budget.remaining()-reserve));
 if(initial.owns&&initial.quality>=3)return first;
 if(budget.remaining()>=.5)evaluate(first==Controller::head?Controller::texture:Controller::head,budget.remaining());
 if(better(t,Controller::texture,h,Controller::head,preferred))return Controller::texture;
 return h.owns?Controller::head:Controller::none;
}
}
