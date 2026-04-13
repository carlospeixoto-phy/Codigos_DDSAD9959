#include <SPI.h>

//def dos pinos
#define BUTTON_PIN 4
#define POWER_DOWN_CONTROL_PIN 2
#define SDIO_3_PIN 7
#define RESET_PIN 8
#define CS_PIN 10
#define UPDATE_PIN 9
char readstring[256]; 
unsigned long REF_CLOCK = 50000000UL; 

//variaveis globais que armazenam as informacoes (estados), vao ser acessadas por multiplas funcoes:
uint8_t reset_pin;
uint8_t cs_pin;
uint8_t update_pin;
unsigned long reference_freq; 
long spirate = 30000000;     

uint32_t core_clock;             
uint64_t reciprocal_core_clock;  
uint8_t last_channels = 0x00;   


uint32_t current_freq_ch0 = 0, current_freq_ch1 = 0, current_freq_ch2 = 0, current_freq_ch3 = 0;
uint16_t current_amp_ch0 = 0, current_amp_ch1 = 0, current_amp_ch2 = 0, current_amp_ch3 = 0;

// arrays
const unsigned int max_instructions = 30000; // precisei diminuir
DMAMEM uint32_t freq_table_ch0[max_instructions];
 uint16_t amp_table_ch0[max_instructions];    //uint32 é maior
DMAMEM uint32_t freq_table_ch1[max_instructions];
 uint16_t amp_table_ch1[max_instructions];
DMAMEM uint32_t freq_table_ch2[max_instructions];
 uint16_t amp_table_ch2[max_instructions];
DMAMEM uint32_t freq_table_ch3[max_instructions];
 uint16_t amp_table_ch3[max_instructions];


typedef enum { STATIC_MODE, TABLE_MODE_RUNNING } OperatingMode; //maquina de estados, dois estados: static:modo manual e running: execucao de tabela, esperando eu apertar o botao
OperatingMode current_mode = STATIC_MODE; //inicia no modo manual

volatile int table_index = 0; 
int table_length = 0; //marcador, diz ao programa em qual passo (indice) da sequencia deve ser executado a seguir
volatile unsigned long last_interrupt_time = 0; // para "debouncing" do botão, armazena o tempo, verifica se ja passou alguns milissegundos desde a ultima vez que a interrupcao foi acionada, se for muito curto, assume q é ruido

typedef enum {
    ChannelNone = 0x00,
    Channel0 = 0x10, 
    Channel1 = 0x20, 
    Channel2 = 0x40, 
    Channel3 = 0x80, 
    ChannelAll = 0xF0
} DDS_ChannelNum;

typedef enum {
    CSR   = 0x00, 
    FR1   = 0x01, 
    FR2   = 0x02, 
    CFR   = 0x03, 
    CFTW0 = 0x04, 
    CPOW0 = 0x05, 
    ACR   = 0x06  
} Register;
//------constantes para Bits de Registradores(define valores de bits especificos para configurar registradores)
//definir bits pro csr, com define pois perdi a classe.
//#define MSB_first 0x00
//#define LSB_first 0x01
#define CSR_SDIO_INPUT_ONLY 0x02 
//#define IO2Wire  0x00 
//#define IO3Wire 0x02 

//fr1 function register 1 (3 bytes wide)
#define chargePump3 0x03
#define VCOGain 0x80 
//#define fr1_pll_bypass 0x40 


//bit pro fr2
#define fr2_allChanAutoClearPhase 0x2000

// Byte 1 (MID - Bits 15:8 gerais) - valores da biblioteca para os campos
#define ModLevels2 0x00
#define RampUpDownOff 0x00
#define Profile0 0x00

// Byte 0 (LSB - Bits 7:0 gerais)
#define SyncClkDisable  0x20 // Valor da lib para o bit 5 deste byte

// CFR Bits (Registrador 0x03 - 3 bytes / 24 bits)
#define DACFullScale 0x000300UL
#define MatchPipeDelay 0x000020UL
#define OutputSineWave 0x000001UL

// ACR Bits (Registrador 0x06 - 3 bytes / 24 bits)
#define ACR_ENUM_MultiplierEnable 0x001000UL


// --- Funções Auxiliares ---
//precisei expressar essas funcoes, na biblioteca estavam dentro da classe
void pulse(uint8_t pin_to_pulse) {
    digitalWrite(pin_to_pulse, HIGH);
        // O pulso precisa de uma certa duração, mas para pinos de controle digital direto
    digitalWrite(pin_to_pulse, LOW);
    // delayMicroseconds(1);
}

void spi_begin() {
    SPI1.beginTransaction(SPISettings(spirate, MSBFIRST, SPI_MODE0)); // ad9959 usa SPI_MODE0 
    digitalWrite(cs_pin, LOW); // Chip Select Ativo Baixo
}

void spi_end() {
    digitalWrite(cs_pin, HIGH); // Chip Select Inativo
    SPI1.endTransaction();
}

// Escreve valor para um registrador do AD9959, envia dado do arduino para um registrador em especifico
// reg_addr: endereço do registrador
// value: valor a ser escrito (até 4 bytes, dependendo do registrador)
// num_bytes: quantos bytes o registrador tem
void write_register_bytes(uint8_t reg_addr, uint32_t value, uint8_t num_bytes) {
    spi_begin();
    SPI1.transfer(reg_addr); 
        // Envia os bytes do valor, do mais significativo (MSB) para o menos significativo (LSB)
    for (int i = num_bytes - 1; i >= 0; i--) {
        SPI1.transfer((value >> (i * 8)) & 0xFF); //envia os bytes de dados do paramentro value para o dds, sao enviados em ordem
    }
    spi_end();
}

// --- Funções de Controle do DDS ---

// Configura quais canais estão ativos para as próximas escritas de registradores de canal
void set_channels(uint8_t channel_mask) {
    // channel_mask é uma combinação de DDS_ChannelNum (ex: Channel0 | Channel1)
    // O CSR também contém bits de configuração do modo SPI
    last_channels = channel_mask | CSR_SDIO_INPUT_ONLY; // Usar 3-wire mode para SPI
    write_register_bytes(CSR, last_channels, 1);
}

void apply_io_update() {
    pulse(update_pin);
}

// Reseta o chip AD9959 e aplica configurações iniciais
void chip_reset_and_configure() {
    pulse(reset_pin); // Pulsa o pino de reset

    // Após o reset, o AD9959 está em um estado padrão.

    set_channels(ChannelNone); 


    set_channels(ChannelAll); // Seleciona todos os canais
    uint32_t cfr_default_value = DACFullScale | MatchPipeDelay | OutputSineWave;
    write_register_bytes(CFR, cfr_default_value, 3);
    set_channels(ChannelNone); // Desseleciona canais após configuração

    apply_io_update(); // Aplica as configurações
    delay(1); 
}


void set_clock(int mult, uint32_t extRefFreq, int32_t calibration_ppb) {
    reference_freq = extRefFreq; // Armazena a frequência nominal globalmente (se precisar)

    
    if (mult < 4 || mult > 20) {
        mult = 1; // Força para 1 (bypass)
    }else if (mult > 1 && mult < 4) { // Força para 1 se estiver entre 1 exclusivo e 4 exclusivo
         mult = 1;
    }
    // calcula o core_clock usando o 'mult' agora corrigido
    uint64_t calibrated_numerator = 1000000000ULL + (long long)calibration_ppb;
    uint64_t temp_core_clock_calc;

    if (mult == 1) {  // PLL Bypassed
        temp_core_clock_calc = ((uint64_t)extRefFreq * calibrated_numerator) / 1000000000ULL;
    } else { // PLL Enabled (mult está garantido como 4-20 aqui)
        temp_core_clock_calc = (((uint64_t)extRefFreq * calibrated_numerator) / 1000000000ULL) * mult;
    }
    core_clock = (uint32_t)temp_core_clock_calc; 
                                                 
    Serial.print("DDS Core Clock configurado para: "); Serial.println(core_clock);
    
    // Calcula o recíproco para conversão freq -> delta
    #define MAX_U64_RECIPROCAL (~0ULL) // (2^64 - 1)
    reciprocal_core_clock = MAX_U64_RECIPROCAL / core_clock;

    // --- Configurar FR1 
    
    uint8_t fr1_byte2_msb = 0; 
    uint8_t fr1_byte1_mid = 0; 
    uint8_t fr1_byte0_lsb = 0; 
    
    // Byte 2 (MSB)
    if (core_clock > 200000000UL) { // Limiar para VCO Gain 
        fr1_byte2_msb |= VCOGain;  // VCOGain é 0x80
    }

    fr1_byte2_msb |= (uint8_t)((mult & 0x1F) << 2); 


    fr1_byte2_msb |= chargePump3;

    fr1_byte1_mid = ModLevels2 | RampUpDownOff | Profile0;

    fr1_byte0_lsb = SyncClkDisable; // SyncClkDisable é 0x20

    uint32_t fr1_value_final = ((uint32_t)fr1_byte2_msb << 16) | ((uint32_t)fr1_byte1_mid << 8) | fr1_byte0_lsb;
    write_register_bytes(FR1, fr1_value_final, 3);

    apply_io_update();
    delay(10);
}

// Converte frequência  para o do Tuning Word (delta), converte para 32 bits
uint32_t frequency_to_delta(uint32_t freq_hz) { 
    uint64_t ftw_intermediate = (uint64_t)freq_hz * reciprocal_core_clock;
    return (uint32_t)((ftw_intermediate + 0x80000000ULL) >> 32);
}

void set_frequency(uint8_t channel_mask, uint32_t freq_hz) {

     // atualiza as variáveis de estado antes de enviar para o dds
    if (channel_mask & Channel0) current_freq_ch0 = freq_hz;
    if (channel_mask & Channel1) current_freq_ch1 = freq_hz;
    if (channel_mask & Channel2) current_freq_ch2 = freq_hz;
    if (channel_mask & Channel3) current_freq_ch3 = freq_hz;

    uint32_t delta = frequency_to_delta(freq_hz);
    set_channels(channel_mask); // Ativa o(s) canal(is) especificado(s)
    write_register_bytes(CFTW0, delta, 4);
}

// amplitude: valor de 0-1023 (10 bits)
void set_amplitude(uint8_t channel_mask, uint16_t amplitude) {
    if (amplitude > 1023) amplitude = 1023;

    // atualiza as variáveis de estado antes de enviar para o DDS
    if (channel_mask & Channel0) current_amp_ch0 = amplitude;
    if (channel_mask & Channel1) current_amp_ch1 = amplitude;
    if (channel_mask & Channel2) current_amp_ch2 = amplitude;
    if (channel_mask & Channel3) current_amp_ch3 = amplitude;

    set_channels(channel_mask);

   
    uint8_t acr_byte1_mid = 0;
    if (amplitude < 1023) { // se não for full scale digital, habilita o multiplicador
        acr_byte1_mid = (ACR_ENUM_MultiplierEnable >> 8) & 0xFF;// Habilita multiplicador
    }
    acr_byte1_mid |= (uint8_t)((amplitude >> 8) & 0x03); // 2 MSBs da amplitude

    uint8_t acr_byte0_lsb = (uint8_t)(amplitude & 0xFF);// 8 LSBs da amplitude

    uint32_t acr_value = ((uint32_t)acr_byte1_mid << 8) | acr_byte0_lsb;
        // Byte MSB (Ramp Rate) é 0x00
    write_register_bytes(ACR, acr_value, 3);
}

// Função que  tinha na classe MyAD9959, zero a fase de todos os canais
void all_chan_auto_clear_phase() {
    set_channels(ChannelAll); // Aplicar a todos os canais (ou aos canais relevantes)
    write_register_bytes(FR2, fr2_allChanAutoClearPhase, 2); //escreve valor especifico no fr2(registrador de controle global)
}

// Inicializa o DDS
void iniciacao(uint8_t rst_pin_param, uint8_t cs_pin_param, uint8_t upd_pin_param, unsigned long ref_freq_param) {
    reset_pin = rst_pin_param;//pega o valor passado pelo rst_pin_param e armazena na global
    cs_pin = cs_pin_param;
    update_pin = upd_pin_param;
    reference_freq = ref_freq_param;

    pinMode(reset_pin, OUTPUT);
    pinMode(cs_pin, OUTPUT);
    pinMode(update_pin, OUTPUT);

    digitalWrite(cs_pin, HIGH);// CS inativo
    digitalWrite(reset_pin, LOW); // Manter em reset baixo inicialmente
    digitalWrite(update_pin, LOW);

    SPI1.begin(); // Inicializa SPI
    chip_reset_and_configure();// Realiza o reset e configuração inicial

}

// --- FUNÇÃO DE INTERRUPÇÃO (ISR) --- executa quando aperto o botao
void exec_list_step() {
  unsigned long interrupt_time = millis();
  if (interrupt_time - last_interrupt_time > 200) {   //verifica se ja passou 200 mili desde a ultima vez q apertei
    if (table_index >= table_length) return;
    set_channels(ChannelAll);  //executa o trabalho
    set_frequency(Channel0, freq_table_ch0[table_index]); set_amplitude(Channel0, amp_table_ch0[table_index]);
    set_frequency(Channel1, freq_table_ch1[table_index]); set_amplitude(Channel1, amp_table_ch1[table_index]);
    set_frequency(Channel2, freq_table_ch2[table_index]); set_amplitude(Channel2, amp_table_ch2[table_index]);
    set_frequency(Channel3, freq_table_ch3[table_index]); set_amplitude(Channel3, amp_table_ch3[table_index]);
    apply_io_update();
    table_index++;
  }
  last_interrupt_time = interrupt_time;
}

void readline() {
  memset(readstring, 0, sizeof(readstring));
  byte bytesLidos = Serial.readBytesUntil('\n', readstring, sizeof(readstring) - 1);
  if (bytesLidos > 0 && readstring[bytesLidos - 1] == '\r') {
    readstring[bytesLidos - 1] = '\0';
  }
}

// --- Arduino Setup ---
void setup() {
    Serial.begin(2000000);
    while (!Serial);  // Pausa o código até a conexão USB ser feita
    Serial.println("AD9959 DDS - Versao Final com Interrupcao");

    pinMode(BUTTON_PIN, INPUT_PULLUP);
    Serial.print("Pino de gatilho (interrupt) configurado no pino: "); Serial.println(BUTTON_PIN);

    //Inicializa os arrays da tabela com zero
    for (int i = 0; i < max_instructions; i++) {
      freq_table_ch0[i] = 0; amp_table_ch0[i] = 0;
      freq_table_ch1[i] = 0; amp_table_ch1[i] = 0;
      freq_table_ch2[i] = 0; amp_table_ch2[i] = 0;
      freq_table_ch3[i] = 0; amp_table_ch3[i] = 0;
    }

    // --- Inicializa Pinos de Controle Externos ao DDS Core ---
    pinMode(POWER_DOWN_CONTROL_PIN, OUTPUT); 
    digitalWrite(POWER_DOWN_CONTROL_PIN, LOW); // Mantém DDS ligado (LOW = ON)

    pinMode(SDIO_3_PIN, OUTPUT); 
    digitalWrite(SDIO_3_PIN, LOW); // Aterra SDIO_3 para modo SPI 3
    
    //--inicializa o DDS--
    iniciacao(RESET_PIN, CS_PIN, UPDATE_PIN, REF_CLOCK);
    Serial.println("DDS Inicializado.");

    int pll_multiplier = 10; 
    set_clock(pll_multiplier, REF_CLOCK, 0);
    Serial.println("Clock do DDS configurado.");

    // Habilita auto-clear phase para todos os canais (ou apenas o que será usado)
    all_chan_auto_clear_phase();
    set_channels(ChannelNone);
    apply_io_update();
    Serial.println("Setup completo. Modo Estatico ativo.");
}

// --- Função loop()  ---
void loop() {
    if (Serial.available() > 0) {
        readline(); // Lê uma linha completa da serial 
        if (strlen(readstring) == 0) return;
        

        //cria uma copia local chamada cmd_buffer do comando recebido readstring para que a funcao strtok possa divi-la em partes
        char cmd_buffer[256];
        strncpy(cmd_buffer, readstring, sizeof(cmd_buffer)); //copia a string (destino,origem,numero max de caracter copiado), bota caaracter nulo onde encontra delimitador(espacos), para quebrar a string
        cmd_buffer[sizeof(cmd_buffer)-1] = '\0'; // Garante terminação com caractere nulo
        
        char* command = strtok(cmd_buffer, " "); // Pega o primeiro token (usando o espaco) e rretorna um ponteiro para o inicio desse token, te dá o "endereço" de onde esse token ("F") começa na memória. A variável command (do tipo char*) armazena esse endereço.
        //char* command declara que a variável command é um ponteiro para um caractere (char). Isso significa que command vai guardar o endereço de memória do primeiro caractere de uma string (ou de um pedaço de uma string).

        //cmd_buffer = F 1 50000000.0 p " " é o delimitador, o caracter q o strtok usa para cortar a string
        //achou o F, depois o 1, depois o 50e6
        //quando a strtok acha um espaco ela substitui com /0
        if (command == NULL) { 
            readstring[0] = '\0'; 
            // string vazia ou apenas espaços, não faz nada
            return; 
        }

        if (strcmp(command, "B") == 0) { // BULK LOAD COMMAND
            char* s_ch = strtok(NULL, " ");
            char* s_idx_start = strtok(NULL, " ");
            if (s_ch && s_idx_start) {
                int ch = atoi(s_ch);
                int idx = atoi(s_idx_start);

                // loop para ler todos os pares de freq/amp na mesma linha
                while (idx < max_instructions) {
                    char* s_freq = strtok(NULL, " ");
                    if (s_freq == NULL) break; // sai do loop se não houver mais dados

                    char* s_amp = strtok(NULL, " ");
                    if (s_amp == NULL) break; // sai se faltar a amplitude

                    uint32_t freq = (uint32_t)atol(s_freq);
                    uint16_t amp = (uint16_t)atoi(s_amp);

                    // Armazena os dados no array
                    switch (ch) {
                        case 0: freq_table_ch0[idx] = freq; amp_table_ch0[idx] = amp; break;
                        case 1: freq_table_ch1[idx] = freq; amp_table_ch1[idx] = amp; break;
                        case 2: freq_table_ch2[idx] = freq; amp_table_ch2[idx] = amp; break;
                        case 3: freq_table_ch3[idx] = freq; amp_table_ch3[idx] = amp; break;
                    }
                    idx++; // avança para o próximo índice
                }
            } else {Serial.println("Erro: Formato invalido para 'B'. Use: B <ch> <idx_start> <f1> <a1> ..."); }
            
        }
        
        else if (strcmp(command, "m") == 0) {
            char* s_mode = strtok(NULL, " ");
            if(s_mode) {
                if(strcmp(s_mode, "t") == 0) {
                    if (table_length > 0) {
                        Serial.println("Entrando no Modo Tabela...");
                        current_mode = TABLE_MODE_RUNNING;
                        table_index = 0;
                        exec_list_step();
                        attachInterrupt(digitalPinToInterrupt(BUTTON_PIN), exec_list_step, RISING);
                        Serial.println("Modo Tabela ATIVO. Pressione o botao para avancar...");
                    } else { Serial.println("Erro: Tamanho da tabela nao definido. Use 'tl <len>'."); }
                } else if (strcmp(s_mode, "s") == 0) {
                    Serial.println("Retornando para Modo Estatico...");
                    detachInterrupt(digitalPinToInterrupt(BUTTON_PIN));
                    current_mode = STATIC_MODE;
                    set_channels(ChannelNone); apply_io_update();
                }
            } else { Serial.println("Erro: Formato invalido. Use 'm t' ou 'm s'."); }
        } 
        else if (strcmp(command, "tl") == 0) {
            char* s_len = strtok(NULL, " ");
            if (s_len) {
                table_length = atoi(s_len);
                if (table_length > max_instructions) table_length = max_instructions;
                Serial.print("OK - Tamanho da tabela definido para "); Serial.println(table_length);
            } else { Serial.println("Erro: Formato invalido. Use 'tl <tamanho>'."); }
        }
        else if (strcmp(command, "status") == 0) {
            Serial.println("--- Status Atual dos Canais ---");
            Serial.print("Canal 0: Freq = "); Serial.print(current_freq_ch0); Serial.print(" Hz, Amp = "); Serial.println(current_amp_ch0);
            Serial.print("Canal 1: Freq = "); Serial.print(current_freq_ch1); Serial.print(" Hz, Amp = "); Serial.println(current_amp_ch1);
            Serial.print("Canal 2: Freq = "); Serial.print(current_freq_ch2); Serial.print(" Hz, Amp = "); Serial.println(current_amp_ch2);
            Serial.print("Canal 3: Freq = "); Serial.print(current_freq_ch3); Serial.print(" Hz, Amp = "); Serial.println(current_amp_ch3);
            Serial.println("-----------------------------");
        }
        else if (current_mode == STATIC_MODE) {
            if (strcmp(command, "F") == 0) {
                char* s_ch = strtok(NULL, " ");
                char* s_freq = strtok(NULL, " ");
                if (s_ch && s_freq) {
                    int ch = atoi(s_ch);
                    uint32_t freq = atol(s_freq);
                    if (ch >= 0 && ch <= 3) {
                        set_frequency((DDS_ChannelNum)(0x10 << ch), freq);
                        apply_io_update();
                        Serial.println("OK");
                    } else { Serial.println("Erro: Canal invalido."); }
                } else { Serial.println("Erro: Formato. Use: F <ch> <freq>"); }
            }  
            else if (strcmp(command, "A") == 0) {
                char* s_ch = strtok(NULL, " ");
                char* s_amp = strtok(NULL, " ");
                if (s_ch && s_amp) {
                    int ch = atoi(s_ch);
                    int amp = atoi(s_amp);
                    if (ch >= 0 && ch <= 3) {
                        set_amplitude((DDS_ChannelNum)(0x10 << ch), amp);
                        apply_io_update();
                        Serial.println("OK");
                    } else { Serial.println("Erro: Canal invalido."); }
                } else { Serial.println("Erro: Formato. Use: A <ch> <amp>"); }
            
            } else if (strcmp(command, "t") == 0) {
                char* s_ch = strtok(NULL, " "); char* s_idx = strtok(NULL, " "); char* s_freq = strtok(NULL, " "); char* s_amp = strtok(NULL, " ");
                if (s_ch && s_idx && s_freq && s_amp) {
                    int ch = atoi(s_ch); int idx = atoi(s_idx); uint32_t freq = (uint32_t)atol(s_freq); uint16_t amp = (uint16_t)atoi(s_amp);
                    if (ch < 0 || ch > 3) { Serial.println("Erro: Canal invalido."); }
                    else if (idx < 0 || idx >= max_instructions) { Serial.println("Erro: Indice fora do range."); }
                    else {
                        switch (ch) {
                            case 0: freq_table_ch0[idx] = freq; amp_table_ch0[idx] = amp; break;
                            case 1: freq_table_ch1[idx] = freq; amp_table_ch1[idx] = amp; break;
                            case 2: freq_table_ch2[idx] = freq; amp_table_ch2[idx] = amp; break;
                            case 3: freq_table_ch3[idx] = freq; amp_table_ch3[idx] = amp; break;
                        }
                        Serial.print("OK - Tabela["); Serial.print(idx); Serial.print("] para Canal "); Serial.print(ch); Serial.println(" carregada.");
                    }
                } else { Serial.println("Erro: Formato invalido. Use: t <ch> <idx> <freq> <amp>"); }
            } else if (strcmp(command, "L") == 0) {
                // (lógica do comando L) 
            }
        } else {
            Serial.println("Info: Comandos de config. desabilitados no Modo Tabela. Use 'm s' para parar.");
        }
        readstring[0] = '\0'; 
    }
    if (current_mode == TABLE_MODE_RUNNING && table_index >= table_length) {
        Serial.println("Fim da Tabela. Retornando para Modo Estatico.");
        detachInterrupt(digitalPinToInterrupt(BUTTON_PIN));
        current_mode = STATIC_MODE;
        set_channels(ChannelNone); apply_io_update();
    }
}