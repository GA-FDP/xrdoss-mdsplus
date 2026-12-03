#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <map>
#include <vector>

#include "NoRenameAuthz.hh"

namespace {

// Grants exactly what it is told to, per operation, and records every call.
class FakeAuthz : public XrdAccAuthorize {
public:
    std::map<Access_Operation, XrdAccPrivs> grants;
    std::vector<Access_Operation> calls;
    int audits = 0, tests = 0;

    XrdAccPrivs Access(const XrdSecEntity *, const char *, const Access_Operation op,
                       XrdOucEnv * = 0) override {
        calls.push_back(op);
        auto it = grants.find(op);
        return it == grants.end() ? XrdAccPriv_None : it->second;
    }
    int Audit(const int, const XrdSecEntity *, const char *, const Access_Operation,
              XrdOucEnv * = 0) override { return ++audits; }
    int Test(const XrdAccPrivs, const Access_Operation) override { return ++tests; }
};

// What XrdSciTokens grants for storage.create (XrdSciTokensAccess.cc:953-957).
FakeAuthz createOnly() {
    FakeAuthz f;
    f.grants = {{AOP_Excl_Create, XrdAccPriv_Create}, {AOP_Mkdir, XrdAccPriv_Mkdir},
                {AOP_Rename, XrdAccPriv_Rename}, {AOP_Excl_Insert, XrdAccPriv_Insert},
                {AOP_Stat, XrdAccPriv_Lookup}, {AOP_Read, XrdAccPriv_Read}};
    return f;
}

// What it grants for storage.modify (XrdSciTokensAccess.cc:961-969).
FakeAuthz modify() {
    FakeAuthz f = createOnly();
    f.grants[AOP_Create] = XrdAccPriv_Create;
    f.grants[AOP_Insert] = XrdAccPriv_Insert;
    f.grants[AOP_Update] = XrdAccPriv_Update;
    f.grants[AOP_Delete] = XrdAccPriv_Delete;
    f.grants[AOP_Chmod]  = XrdAccPriv_Chmod;
    return f;
}

}  // namespace

TEST_CASE("a create-only token may not rename") {
    FakeAuthz inner = createOnly();
    fdp::NoRenameAuthz guard(&inner);
    CHECK(guard.Access(nullptr, "/fdp-d3d/cmf/store/files/md5/ab/cd", AOP_Rename) == XrdAccPriv_None);
}

TEST_CASE("a modify token may rename") {
    FakeAuthz inner = modify();
    fdp::NoRenameAuthz guard(&inner);
    CHECK(guard.Access(nullptr, "/fdp-d3d/x", AOP_Rename) == XrdAccPriv_Rename);
}

TEST_CASE("a rename the inner authorizer refuses stays refused, without asking about delete") {
    FakeAuthz inner;  // grants nothing
    fdp::NoRenameAuthz guard(&inner);
    CHECK(guard.Access(nullptr, "/fdp-d3d/x", AOP_Rename) == XrdAccPriv_None);
    CHECK(inner.calls == std::vector<Access_Operation>{AOP_Rename});
}

TEST_CASE("every other operation is passed through unchanged") {
    FakeAuthz inner = createOnly();
    fdp::NoRenameAuthz guard(&inner);
    for (auto op : {AOP_Excl_Create, AOP_Mkdir, AOP_Excl_Insert, AOP_Stat, AOP_Read,
                    AOP_Create, AOP_Update, AOP_Delete, AOP_Insert, AOP_Chmod}) {
        CHECK(guard.Access(nullptr, "/fdp-d3d/x", op) == inner.Access(nullptr, "/fdp-d3d/x", op));
    }
}

TEST_CASE("AOP_Any drops the rename privilege when delete is absent") {
    FakeAuthz inner;
    inner.grants[AOP_Any] = XrdAccPrivs(XrdAccPriv_Rename | XrdAccPriv_Read | XrdAccPriv_Create);
    fdp::NoRenameAuthz guard(&inner);
    CHECK(guard.Access(nullptr, "/fdp-d3d/x", AOP_Any) ==
          XrdAccPrivs(XrdAccPriv_Read | XrdAccPriv_Create));
}

TEST_CASE("AOP_Any keeps the rename privilege when delete is present") {
    FakeAuthz inner;
    inner.grants[AOP_Any] = XrdAccPriv_All;
    fdp::NoRenameAuthz guard(&inner);
    CHECK(guard.Access(nullptr, "/fdp-d3d/x", AOP_Any) == XrdAccPriv_All);
}

TEST_CASE("Audit and Test are forwarded") {
    FakeAuthz inner;
    fdp::NoRenameAuthz guard(&inner);
    CHECK(guard.Audit(1, nullptr, "/x", AOP_Read) == 1);
    CHECK(guard.Test(XrdAccPriv_Read, AOP_Read) == 1);
}
