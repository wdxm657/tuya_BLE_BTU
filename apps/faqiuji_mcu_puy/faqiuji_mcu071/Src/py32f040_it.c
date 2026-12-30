#include "main.h"
#include "faqiuji_es8311.h"

void NMI_Handler(void)
{
}

void HardFault_Handler(void)
{
  for (;;) {
  }
}

void DMA1_Channel2_3_IRQHandler(void)
{
  es8311_dma_irq();
}
