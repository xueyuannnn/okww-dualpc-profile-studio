    test("NVIDIA filter skips unreadable or already disabled switches", [] {
        NvidiaFilters state;
        require(nvidiaFilterPlan(state).empty(), "missing driver should have no filter plan");
        state.executable = L"C:\\Fixture\\NVIDIA App.exe";
        require(nvidiaFilterPlan(state).empty(), "unknown must not be treated as enabled");
        state.enabled = false;
        require(nvidiaFilterPlan(state).empty(), "already off must not be toggled");
    });
    test("Enabled NVIDIA filter is backed up and restored in isolation", [&] {
        NvidiaFilters state{L"C:\\Fixture\\NVIDIA App.exe", {}, true};
        auto plan = nvidiaFilterPlan(state);
        require(plan.size() == 1 && plan[0].kind == "nvidiaFilter" &&
                plan[0].before == true && plan[0].after == false, "bad NVIDIA plan");
        MemorySystem mock;
        Session session(root / L"nvidia-filter", mock);
        session.apply(plan, "filter test");
        require(mock.read(plan.front()) == false && mock.writes == 1, "filter not disabled");
        require(session.restore() && mock.read(plan.front()) == true && mock.writes == 2,
                "filter not restored");
    });
