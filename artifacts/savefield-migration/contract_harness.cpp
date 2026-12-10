#include <components/esm3/esmreader.hpp>
#include <components/esm3/esmwriter.hpp>
#include <components/esm3/savefieldmigration.hpp>
#include <components/esm3/statstate.hpp>
#include <cassert>
#include <cmath>
#include <iostream>
#include <memory>
#include <sstream>
using namespace ESM;
template<class F> std::unique_ptr<ESMReader> makeReader(FormatVersion v, F f){ auto st=std::make_unique<std::stringstream>(); ESMWriter w; w.setFormatVersion(v); w.save(*st); w.startRecord("PLAY"); f(w); w.endRecord("PLAY"); w.close(); auto r=std::make_unique<ESMReader>(); r->open(std::move(st),"stream"); return r; }
void seek(ESMReader& r, FormatVersion v){ assert(r.getFormatVersion()==v); assert(r.hasMoreRecs()); assert(r.getRecName()=="PLAY"); r.getRecHeader(); }
int main(){
 constexpr auto v=MaxFixedStatsFormatVersion;
 auto r=makeReader(v,[](ESMWriter& w){ StatState<float> s; s.mBase=12.25f; s.mMod=-3.5f; s.mCurrent=8.75f; s.mDamage=1.125f; s.mProgress=.5f; s.save(w); }); seek(*r,v);
 SaveFieldMigration m; auto s=m.migrateLegacyStat(*r,v,SaveFieldPath{"PLAY","NPCS","skill[0]"});
 assert(s.mBase==12.25f && s.mMod==-3.5f && s.mCurrent==8.75f && s.mDamage==1.125f && s.mProgress==.5f);
 auto r2=makeReader(MaxIntFallbackFormatVersion,[](ESMWriter& w){ w.startSubRecord("STMO"); w.writeT<int32_t>(7); w.endRecord("STMO"); }); seek(*r2,MaxIntFallbackFormatVersion);
 try { SaveFieldMigration x; x.migrateLegacyStat(*r2,MaxIntFallbackFormatVersion,SaveFieldPath{"PLAY","state","skill[0]"}); assert(false); } catch(const MissingSaveFieldError& e){ assert(e.getPath().mSubrecord=="STBA"); assert(e.getPath().mField=="skill[0]"); assert(std::string(e.what()).find("STMO")!=std::string::npos); }
 auto r3=makeReader(v,[](ESMWriter& w){ StatState<float> s; s.mBase=1; s.save(w); }); seek(*r3,v); SaveMigrationLimits lim; lim.mMaxFieldBytes=3; SaveFieldMigration x(lim);
 try { x.migrateLegacyStat(*r3,v,SaveFieldPath{"PLAY","state","attribute[0]"}); assert(false); } catch(const SaveMigrationLimitError& e){ assert(e.getPath().mSubrecord=="STBA"); assert(x.getPeakLiveBytes()==0); }
 constexpr std::size_t count=6; auto r4=makeReader(v,[&](ESMWriter& w){ for(std::size_t i=0;i<count;++i){ StatState<float> s; s.mBase=i+1; s.mMod=i+2; s.mCurrent=i+3; s.mDamage=.5f; s.mProgress=.25f; s.save(w); } }); seek(*r4,v); SaveMigrationLimits lim2; lim2.mMaxFieldBytes=64; SaveFieldMigration y(lim2); float sum=0; y.migrateLegacyStats(*r4,v,count,SaveFieldPath{"PLAY","NPCS","skill"},[&](const StatState<float>& z){ sum+=z.mBase; }); assert(sum==21.f); assert(y.getPeakLiveBytes()<lim2.mMaxFieldBytes); assert(y.getTotalBytesRead()>lim2.mMaxFieldBytes);
 auto r5=makeReader(MaxIntFallbackFormatVersion,[](ESMWriter& w){ StatState<int> s; s.mBase=(1<<24)+1; s.save(w); }); seek(*r5,MaxIntFallbackFormatVersion);
 try { SaveFieldMigration z; z.migrateLegacyStat(*r5,MaxIntFallbackFormatVersion,SaveFieldPath{"PLAY","state","attribute[0]"}); assert(false); } catch(const SaveNumericSemanticsError& e){ assert(e.getPath().mSubrecord=="STBA"); }
 std::cout<<"all ok\n";
}
