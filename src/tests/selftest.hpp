#pragma once

namespace boot {
    struct BootSnapshot;
}

namespace selftest {
    // Run in this order, before the console allocates heap memory.
    void physical(const boot::BootSnapshot& snapshot);
    void paging(const boot::BootSnapshot& snapshot);
    void heap();

    // Run after the associated driver is initialised.
    void initrd();
    void graphics_demo();
    void log_demo();
	void scheduler();
	void preemption();
	void sleeping();
	void spinlocks();
	void tlb_shootdowns();
}
