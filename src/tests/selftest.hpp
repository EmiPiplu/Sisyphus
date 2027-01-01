#pragma once

namespace boot {
    struct BootSnapshot;
}

namespace selftest {
    // Early boot validation.
    bool interrupt_dispatch();
    bool rtc_decoder();
    bool wallclock_conversion();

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
	void smp_scheduler();
	void spinlocks();
	void tlb_shootdowns();
	bool initialise_smp_paging();
	void smp_paging();
	void smp_runtime();
	void thread_pool();
	void framebuffer_hammer();
	void input();
	void keyboard_layout();
	bool start_input_demo();
	void block_devices();
}
