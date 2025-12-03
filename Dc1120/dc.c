#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define DC_BASE_ADDR 0x21000000
#define PACKET_SIZE 16  // 128位 = 16字节

// 128位数据结构
typedef struct {
    uint64_t low;
    uint64_t high;
} packet_128bit_t;

static inline void mmio_write_128bit(uint64_t addr, const packet_128bit_t *data) {
    // 直接按字节写入128位数据
    volatile packet_128bit_t *ptr = (volatile packet_128bit_t *)addr;
    *ptr = *data;
    // 内存屏障确保写入完成
    asm volatile("mfence" ::: "memory");
}

int main() {
    printf("Starting DataController test...\n");
    printf("DC base address: 0x%llx\n", (unsigned long long)DC_BASE_ADDR);
    
    printf("Sending 10x 128-bit data packets to DataController...\n");
    
    // 10个不同的128位测试数据
    packet_128bit_t test_data[10] = {
        {0x1122334455667788ULL, 0x99AABBCCDDEEFF00ULL},
        {0x2233445566778899ULL, 0xAABBCCDDEEFF0011ULL},
        {0x33445566778899AAULL, 0xBBCCDDEEFF001122ULL},
        {0x445566778899AABBULL, 0xCCDDEEFF00112233ULL},
        {0x5566778899AABBCCULL, 0xDDEEFF0011223344ULL},
        {0x66778899AABBCCDDULL, 0xEEFF001122334455ULL},
        {0x778899AABBCCDDEEULL, 0xFF00112233445566ULL},
        {0x8899AABBCCDDEEFFULL, 0x0011223344556677ULL},
        {0x99AABBCCDDEEFF00ULL, 0x1122334455667788ULL},
        {0xAABBCCDDEEFF0011ULL, 0x2233445566778899ULL}
    };
    
    for (int i = 0; i < 10; i++) {
        // 每个数据包使用不同的地址（在DC地址范围内递增）
        uint64_t packet_addr = DC_BASE_ADDR + (i * PACKET_SIZE);
        
        printf("Sending Packet %d:\n", i);
        printf("  Addr=0x%016llx\n", (unsigned long long)packet_addr);
        printf("  Data=0x%016llx%016llx\n", 
               (unsigned long long)test_data[i].high,
               (unsigned long long)test_data[i].low);
        
        // 一次性写入完整的128位数据
        mmio_write_128bit(packet_addr, &test_data[i]);
        
        // 等待这个数据包处理完成
        printf("Waiting for packet %d processing...\n", i);
        for (int j = 0; j < 5000; j++) {
            asm volatile("nop");
        }
        
        printf("Packet %d completed.\n", i);
    }
    
    printf("All 10 packets sent successfully.\n");
    
    // 最终等待确保所有处理完成
    for (int i = 0; i < 10000; i++) {
        asm volatile("nop");
    }
    
    printf("Test completed successfully.\n");
    
    return 0;
}