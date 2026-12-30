#include "main.h"
#include "faqiuji_audio.h"
#include "faqiuji_es8311.h"

void NMI_Handler(void)
{
}

void HardFault_Handler(void)
{
  for (;;) {
  }
}

void TIM6_LPTIM1_DAC_IRQHandler(void)
{
  faqiuji_audio_sample_irq();
}

void DMA1_Channel2_3_IRQHandler(void)
{
  es8311_dma_irq();
}
