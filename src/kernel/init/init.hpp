#pragma once

namespace boot {
    struct BootSnapshot;
}

namespace kernel::init {
    void cpu();
    void boot_block(const void* info, boot::BootSnapshot& snapshot);
    void memory(const boot::BootSnapshot& snapshot);
    void resources(const boot::BootSnapshot& snapshot);
    void display(const boot::BootSnapshot& snapshot);
    void platform(const boot::BootSnapshot& snapshot);
	void acpi_tables(const boot::BootSnapshot& snapshot);
	void timers(const boot::BootSnapshot& snapshot);
	void tsc();
	void clocksource();
	void timer_interrupts();
	void rtc();
	void smp_paging();
	void smp_startup();
	void ap_preemption();
	void usb(const boot::BootSnapshot& snapshot);
	void nvme(const boot::BootSnapshot& snapshot);
}
