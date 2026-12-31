// Native x86-64 glue for the tiny kernel test: COM1 serial and CPU halt.
// Kept deliberately small so it can be linked as one support object until
// chord's declarative [native] section lands.

typedef unsigned long usize_t;

static inline void outb(unsigned short port, unsigned char value) {
    __asm__ volatile("outb %0, %1" : : "a"(value), "Nd"(port));
}

static inline unsigned char inb(unsigned short port) {
    unsigned char value;
    __asm__ volatile("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

void serial_init(void) {
    outb(0x3F8 + 1, 0x00);    // disable interrupts
    outb(0x3F8 + 3, 0x80);    // DLAB
    outb(0x3F8 + 0, 0x01);    // 115200 baud divisor low (1)
    outb(0x3F8 + 1, 0x00);    // divisor high
    outb(0x3F8 + 3, 0x03);    // 8N1
    outb(0x3F8 + 2, 0xC7);    // FIFO
    outb(0x3F8 + 4, 0x0B);    // IRQs enabled, RTS/DSR set
}

void serial_putc(unsigned char c) {
    while ((inb(0x3F8 + 5) & 0x20) == 0) { }
    outb(0x3F8, c);
}

void cpu_halt(void) {
    for (;;) {
        __asm__ volatile("hlt");
    }
}
