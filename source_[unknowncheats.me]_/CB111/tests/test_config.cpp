#include "../config.hpp"
#include "test_util.hpp"
#include <cstdio>
#include <cstring>

static const char* kPath = "test_cb.ini";

void RunConfigTests() {
    cb::Config d = cb::DefaultConfig();
    CHECK(d.bind_ip == "0.0.0.0" && d.port == 1234 && d.baud == 4000000);
    CHECK(d.colors[0].enabled && d.colors[1].enabled && d.colors[2].enabled);
    CHECK(d.aim_bind.kind == 1 && d.aim_bind.key == 2);
    CHECK(d.toggle_bind.mode == 1);

    std::remove(kPath);
    cb::Config untouched = cb::DefaultConfig();
    CHECK(!cb::ConfigLoad(kPath, untouched));        // missing file
    CHECK(untouched.port == 1234);

    cb::Config in = cb::DefaultConfig();
    in.port = 4321; in.bind_ip = "192.168.1.50"; in.sens = 0.317f;
    in.colors[1].enabled = false; in.tolerance = 21.5f;
    in.com_port = "COM7"; in.aim_bind = cb::Bind{2, 'Q', 1};
    CHECK(cb::ConfigSave(kPath, in));

    cb::Config out;
    CHECK(cb::ConfigLoad(kPath, out));
    CHECK(out.port == 4321 && out.bind_ip == "192.168.1.50");
    CHECK(out.sens > 0.316f && out.sens < 0.318f);
    CHECK(out.tolerance > 21.4f && out.tolerance < 21.6f);
    CHECK(!out.colors[1].enabled && out.colors[0].enabled);
    CHECK(out.com_port == "COM7" && out.aim_bind.kind == 2 && out.aim_bind.key == 'Q');
    std::remove(kPath);

    cb::ConfigStore store(cb::DefaultConfig());
    CHECK(store.Snapshot().port == 1234);
    store.Edit([](cb::Config& c) { c.port = 5555; });
    CHECK(store.Snapshot().port == 5555);
    cb::Config next = store.Snapshot(); next.port = 6666;
    store.Update(next);
    CHECK(store.Snapshot().port == 6666);
}
