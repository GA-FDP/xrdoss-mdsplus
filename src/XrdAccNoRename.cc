// Loaded with `ofs.authlib ++ /plugins/libXrdAccNoRename.so` AFTER the
// SciTokens authlib, so XRootD hands us the SciTokens authorizer to wrap.
#include <XrdAcc/XrdAccAuthorize.hh>
#include <XrdSys/XrdSysError.hh>
#include <XrdSys/XrdSysLogger.hh>
#include <XrdVersion.hh>

#include "NoRenameAuthz.hh"

XrdVERSIONINFO(XrdAccAuthorizeObjAdd, XrdAccNoRename);

extern "C" XrdAccAuthorize *XrdAccAuthorizeObjAdd(XrdSysLogger *lp, const char * /*cfn*/,
                                                  const char * /*parm*/, XrdOucEnv * /*envP*/,
                                                  XrdAccAuthorize *accP) {
    XrdSysError log(lp, "norename_");
    if (!accP) {
        // Loaded with nothing to wrap: refuse to start rather than run open.
        log.Say("Config norename: no authorization plugin to wrap; failing");
        return nullptr;
    }
    log.Say("Config norename: rename now also requires delete on the source");
    return new fdp::NoRenameAuthz(accP);
}
