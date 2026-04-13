import serial
import time
# carrega varios passos de uma vez em 1 linha só de comando
porta_serial = '/dev/cu.usbmodem141795301'
baud_rate = 2000000

SEQUENCIAS_POR_CANAL = {
    0: {'inicio_hz': 10e6, 'passo_hz': 1e6, 'amplitude': 1023},
    1: {'inicio_hz': 10e6, 'passo_hz': 1e6,  'amplitude': 1023},
    2: {'inicio_hz': 34e6, 'passo_hz': 1e6,  'amplitude': 1023},
    3: {'inicio_hz': 10e6, 'passo_hz': 1e6, 'amplitude': 1023}
}

# variáveis de estado
arduino = None
comprimento_tabela = 0


def enviar_comando_e_aguardar(arduino_port, command_str):
    comando_completo = command_str + '\r\n'
    arduino_port.write(comando_completo.encode('utf-8'))
    time.sleep(0.01)
    resposta_completa = ""
    while arduino_port.in_waiting > 0:
        resposta_completa += arduino_port.read(
            arduino_port.in_waiting).decode('utf-8', errors='ignore')
        time.sleep(0.005)
    if resposta_completa:
        for linha in resposta_completa.strip().split('\n'):
            print(f"   <- Resposta: {linha.strip()}")


def conectar():
    global arduino
    if arduino and arduino.is_open:
        print("\n>> Você já está conectado.")
        return
    try:
        print(f"\nTentando conectar a {porta_serial}...")
        arduino = serial.Serial(
            port=porta_serial, baudrate=baud_rate, timeout=1)
        time.sleep(2)
        print(">> Conexão estabelecida com sucesso!")
        if arduino.in_waiting > 0:
            time.sleep(0.5)
            arduino.read(arduino.in_waiting)
    except serial.SerialException as e:
        print(f"\nERRO: Não foi possível conectar.\n{e}")
        arduino = None


def desconectar():
    global arduino
    if arduino and arduino.is_open:
        arduino.close()
        print("\n>> Conexão serial fechada.")
    arduino = None


def obter_canais_selecionados(acao="usar"):
    while True:
        try:
            ch_input = input(
                f" > Digite os canais para {acao}, separados por vírgula (ex: 0,1,3) ou 'todos': ")
            if ch_input.lower() == 'todos':
                return [0, 1, 2, 3]
            canais = [int(ch.strip()) for ch in ch_input.split(',')]
            if all(0 <= ch <= 3 for ch in canais):
                return canais
            else:
                print("   ERRO: Por favor, insira apenas números de canal entre 0 e 3.")
        except ValueError:
            print("   ERRO: Entrada inválida. Use o formato '0,1,3'.")


def carregar_tabela():
    """Pergunta o tamanho, sincroniza e carrega os dados em massa com o comando 'B'."""
    global comprimento_tabela
    if not (arduino and arduino.is_open):
        print("\nERRO: Conecte-se ao Arduino primeiro (Opção 1).")
        return

    try:
        num_passos_a_carregar = int(
            input(" > Quantos passos deseja carregar na tabela? "))
        if num_passos_a_carregar <= 0:
            print("   ERRO: O número de passos tem que ser maior que zero.")
            return

        print(f"\n>> Sincronizando comprimento da tabela com o Arduino...")
        comprimento_tabela = num_passos_a_carregar
        enviar_comando_e_aguardar(arduino, f"tl {comprimento_tabela}")

        canais_selecionados = obter_canais_selecionados("carregar")
        print(
            f"\n--- INICIANDO CARGA EM MASSA PARA OS CANAIS {canais_selecionados} ---")

        PASSOS_POR_BLOCO = 15  # << Empacota

        for ch in canais_selecionados:
            print(f"\n > Carregando dados para o Canal {ch}...")
            sequencia = SEQUENCIAS_POR_CANAL[ch]

            for i_bloco in range(0, num_passos_a_carregar, PASSOS_POR_BLOCO):
                # começa a montar o comando de bloco
                comando_b = f"B {ch} {i_bloco}"

                # adiciona os dados de cada passo ao comando
                for i in range(i_bloco, min(i_bloco + PASSOS_POR_BLOCO, num_passos_a_carregar)):
                    frequencia = sequencia['inicio_hz'] + \
                        (i * sequencia['passo_hz'])
                    amplitude = sequencia['amplitude']
                    comando_b += f" {frequencia:.0f} {amplitude}"

                # Envia o comando de bloco completo
                enviar_comando_e_aguardar(arduino, comando_b)

        print("\n--- CARGA DA TABELA CONCLUÍDA ---")

    except ValueError:
        print("   ERRO: Entrada inválida. Por favor, insira um número.")


def executar_tabela():
    """Envia os comandos 'L' para os canais selecionados, usando o comprimento já definido."""
    if not (arduino and arduino.is_open):
        print("\nERRO: Conecte-se ao Arduino primeiro (Opção 1).")
        return

    if comprimento_tabela == 0:
        print(
            "\nERRO: O comprimento da tabela é 0. Carregue uma tabela primeiro (Opção 2).")
        return

    canais_selecionados = obter_canais_selecionados("executar")
    print(
        f"\n--- INICIANDO EXECUÇÃO DE {comprimento_tabela} PASSOS PARA OS CANAIS {canais_selecionados} ---")

    for i in range(comprimento_tabela):
        print(f"\n > Executando Passo {i}...")
        for ch in canais_selecionados:
            comando = f"L {ch} {i}"
            enviar_comando_e_aguardar(arduino, comando)
        print(f"   Aguardando 1 segundo...")
        time.sleep(1)
    print("\n--- SEQUÊNCIA EXECUTADA ---")


def enviar_comando_manual():
    if not (arduino and arduino.is_open):
        print("\nERRO: Conecte-se ao Arduino primeiro (Opção 1).")
        return
    try:
        comando = input(
            "   Digite o comando manual (ex: m t, status, m s) > ")
        if comando:
            enviar_comando_e_aguardar(arduino, comando)
    except KeyboardInterrupt:
        print()
        return


def mostrar_menu():
    status = "CONECTADO" if arduino and arduino.is_open else "DESCONECTADO"
    print("\n" + "="*40)
    print(f" PAINEL DE CONTROLE DDS (Status: {status})")
    print(f" Comprimento da Tabela: {comprimento_tabela} passos")
    print("="*40)
    print("1. Conectar ao Arduino")
    print("2. Carregar Tabela para Canais")
    print("3. Executar Tabela para Canais")
    print("4. Enviar Comando Manual")
    print("0. Sair")
    print("="*40)
    return input("Escolha uma opção: ")


# FLUXO PRINCIPAL
if __name__ == "__main__":
    while True:
        escolha = mostrar_menu()
        if escolha == '1':
            conectar()
        elif escolha == '2':
            carregar_tabela()
        elif escolha == '3':
            executar_tabela()
        elif escolha == '4':
            enviar_comando_manual()
        elif escolha == '0':
            desconectar()
            break
        else:
            print("\nOpção inválida. Tente novamente.")
    print("Programa encerrado.")
