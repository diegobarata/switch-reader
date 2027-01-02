# Switch Reader v2.1.0 — Leitor Estilo Kindle para Nintendo Switch OLED

O **Switch Reader v2.1.0** transforma um **Nintendo Switch desbloqueado** (com calibração especial para o **Switch OLED**) em um leitor digital completo estilo **Kindle Paperwhite / Oasis**, integrado a um servidor próprio controlado por você (com painel web de envio de `.epub` e conversor **PDF / MOBI / AZW3 → EPUB**).

---

## Sumário

1. [Principais Funcionalidades (v2.1.0)](#1-principais-funcionalidades-v210)
2. [Modo Papel 2.0 (Papel Dia, Papel Noite e Ajuste Manual)](#2-modo-papel-20-papel-dia-papel-noite-e-ajuste-manual)
3. [Requisitos e Compatibilidade](#3-requisitos-e-compatibilidade)
4. [Como Instalar no Nintendo Switch (via MTP / DBI)](#4-como-instalar-no-nintendo-switch-via-mtp--dbi)
5. [Como Iniciar o Servidor e Configurar Sua Senha Fixa](#5-como-iniciar-o-servidor-e-configurar-sua-senha-fixa)
6. [Como Enviar, Converter e Baixar Livros](#6-como-enviar-converter-e-baixar-livros)
7. [Guia Completo de Controles e Atalhos na Leitura](#7-guia-completo-de-controles-e-atalhos-na-leitura)
8. [Estrutura de Pastas no Cartão SD](#8-estrutura-de-pastas-no-cartão-sd)

---

## 1. Principais Funcionalidades (v2.1.0)

- **Numeração de linhas:** ative em **Configurar → Números de linha** ou no menu **Aa** durante a leitura. Os números aparecem na margem esquerda e recomeçam em 1 a cada tela. Em duas colunas, a contagem continua na coluna da direita.
- **Tempo de leitura:** cada cartão em **Meus Livros** mostra o tempo acumulado no Switch em horas e minutos. A contagem começa a partir da atualização e pausa nos menus, em segundo plano e ao atingir o tempo de inatividade configurado.
- **Modo Papel 2.0 (E-Ink Simulation):** modos **Papel Dia** e **Papel Noite** com calibração automática de folha fosca, textura orgânica de fibra de papel, contraste óptico da tinta, potência da iluminação (`lbl`), dimmer noturno e filtro de luz azul — mantendo **100% dos controles manuais liberados** para ajuste fino a qualquer momento.
- **6 Paletas Calibradas para OLED e Papel:** *Papel Dia*, *Papel Noite*, *OLED Carvão (Anti-Smear)*, *OLED Preto Puro (`#000000`)*, *Noturno Âmbar* e *Sépia Clássico*.
- **Rotação em Tela Cheia (`0°`, `90°` e `270°`):** leia na horizontal (1 ou 2 colunas estilo livro aberto) ou segure o Switch OLED **em pé na vertical como um Kindle**, preenchendo 100% da tela de borda a borda com toque remapeado automaticamente.
- **Motor EPUB Refluível em Tempo Real:** ajuste o tamanho da fonte de **`16 px` a `44 px`** (`A-` / `A+`) sem perder a frase exata em que você estava lendo.
- **Grifos Persistentes em 4 Cores:** grife trechos com **toque longo** na tela (ou com o **Joy-Con** no modo cursor `X`), escolha entre *Amarelo*, *Verde*, *Azul* e *Rosa*, consulte a lista de grifos do livro para pular direto à página, sincronize com o servidor e exporte seus grifos em **Markdown (`.md`)**.
- **Navegação Livre:** virar página por toque, *swipe* ou botões, barra deslizante (*scrubber*) de páginas, avanço rápido entre capítulos, **Sumário (TOC)** interativo e histórico de retorno (`B`).
- **Controle de Luz em Duas Camadas:** controle direto do brilho físico do Switch (`libnx lbl`) + dimmer extra por software (para ler abaixo do brilho mínimo de hardware no escuro total) + corte de luz azul + gesto rápido deslizando o dedo na **borda esquerda da tela**.
- **Painel Web com 2 Abas Separadas:**
  - **Aba 1 — Biblioteca & Upload EPUB:** envio *drag-and-drop* de `.epub`, extração automática de capa e metadados, busca, edição e exportação de grifos.
  - **Aba 2 — Conversor PDF / MOBI / AZW3 → EPUB:** converte documentos para `.epub` refluível com **pré-visualização estilo Switch OLED/Papel** no navegador e download direto.
- **Conexão Simplificada por Senha Fixa Local:** você define uma única senha pessoal no seu PC (`iniciar-servidor.bat`), salva apenas em `server/.env` (nunca enviada ao GitHub), e o Switch conecta automaticamente em todas as aberturas.

---

## 2. Modo Papel 2.0 (Papel Dia, Papel Noite e Ajuste Manual)

Na tela de leitura, toque no centro da tela (ou aperte **`Y`**) e abra o botão **`Papel`** no topo para acessar a simulação de folha impressa:

| Parâmetro Calibrado | **Papel Dia** (Automático) | **Papel Noite** (Automático) | **Ajuste Manual** |
|---|---|---|---|
| **Folha & Tinta** | Creme-algodão fosco (`#EFE7D4`) + tinta carvão (`#2E2A25`) | Grafite orgânico quente (`#171512`) + tinta pergaminho (`#CEBFA4`) | Livre entre as **6 paletas** em `Aa` |
| **Potência da Iluminação (Hardware)** | `62%` (sensor auto desligado para luz estável) | `18%` (baixa emissão do painel OLED) | Livre de `0%` a `100%` (ou Sensor Auto ON) |
| **Dimmer Noturno Extra** | `0%` | `22%` (conforto em quarto escuro) | Livre de `0%` a `65%` |
| **Corte de Luz Azul (Filtro Quente)** | `10%` (remove o branco azulado artificial) | `32%` (proteção noturna / melatonina) | Livre de `0%` a `55%` |
| **Contraste Óptico da Tinta** | `92%` (imita tinta absorvida na fibra) | `86%` (elimina *halation*/brilho fantasma nas letras) | Livre de `75%` a `115%` |
| **Textura e Fibra Fosca de Papel** | **Ligada** (micro-grão + sombra sutil de borda de folha) | **Ligada** (quebra o aspecto vítreo da tela) | Ligada ou Desligada livremente |

> **Liberdade total de ajuste manual:** ativar **Papel Dia** ou **Papel Noite** nunca bloqueia os ajustes manuais. Se você quiser partir do *Papel Noite* e aumentar um pouco o brilho (deslizando na borda esquerda ou no menu **Luz**), o app mantém a textura, o contraste e o filtro de luz azul e muda o status para **Ajuste Manual** sem sobrescrever sua escolha. Para voltar à calibração automática, basta tocar novamente em **Papel Dia** ou **Papel Noite**.

---

## 3. Requisitos e Compatibilidade

- **Console:** Nintendo Switch desbloqueado com **Atmosphère** (testado e validado no **Switch OLED — Firmware 23.6.0 / Atmosphère 1.12.3 / pacote CNX**, compilado com **`libnx 4.12+`**).
- **Modos de execução no Switch:** funciona tanto em **Full RAM** (Title Takeover segurando `R` ao abrir um jogo ou via NSP Forwarder) quanto pelo **Álbum** (Applet Mode).
- **Servidor (opcional para catálogo Wi-Fi e conversor):** Windows, Linux ou Docker com **Python 3.11+**.

---

## 4. Como Instalar no Nintendo Switch (via MTP / DBI)

### 4.1 Obter o arquivo `switch-reader.nro`
- Baixe o artifact **`switch-reader-nro`** da execução mais recente na aba **Actions** do GitHub (`https://github.com/diegobarata/switch-reader/actions`) e extraia o arquivo `switch-reader.nro`.

### 4.2 Transferir para o Switch pelo cabo USB (sem tirar o cartão SD)
1. No Switch, abra o **Homebrew Menu** e inicie o **DBI**.
2. Escolha **`Run MTP responder`** (ou **`Executar MTP responder`**) e conecte o cabo USB-C ao computador.
3. No Explorador de Arquivos do Windows, abra **`Este Computador` → `Switch` → `1: External SD Card` (ou `1: SD Card`)**.
4. Entre na pasta **`switch`**, crie a pasta **`switch-reader`** (se ainda não existir) e copie o **`switch-reader.nro`** para dentro dela:
   ```text
   switch/switch-reader/switch-reader.nro
   ```
5. Para **atualizar** de uma versão anterior para a **v2.1.0**, basta substituir apenas o `switch-reader.nro` (seus livros, grifos, progresso e `config.json` são mantidos).
6. Pressione **`X`** ou **`B`** no DBI para encerrar o MTP. O **Switch Reader** já estará disponível no Homebrew Menu.

---

## 5. Como Iniciar o Servidor e Configurar Sua Senha Fixa

### Primeira vez (preparar ambiente Python no Windows — apenas 1 vez)
Caso a pasta `server\.venv` ainda não exista:
```powershell
cd server
python -m venv .venv
.\.venv\Scripts\pip install -r requirements.txt
```

### Uso diário (1 duplo clique)
1. Na raiz do projeto, dê dois cliques em **`iniciar-servidor.bat`**.
2. **Na primeira execução**, ele pedirá que você escolha uma **senha fixa pessoal**. Essa senha é gravada apenas no seu computador em `server/.env` (protegida pelo `.gitignore`, nunca enviada ao GitHub).
3. A janela mostrará:
   - **Painel no PC:** `http://localhost:8080/admin`
   - **URL para colocar no Switch:** `http://<IP_DO_SEU_PC>:8080` (ex.: `http://192.168.1.8:8080`)
4. **Se quiser trocar sua senha no futuro:** basta dar dois cliques em **`trocar-senha.bat`**.

### Conectar o Switch ao Servidor (apenas 1 vez)
1. Garanta que o Switch esteja na mesma rede local do computador.
2. Abra o **Switch Reader** e toque em **`Configurar`** (ou aperte **`Y`**).
3. Informe a **URL do Servidor** exibida no terminal do PC e a sua **Senha do Servidor**.
4. Toque em **`Testar agora`** para confirmar (*"Conectado ao servidor!"*). A configuração fica salva permanentemente no Switch e o catálogo sincroniza sozinho ao abrir o app.

---

## 6. Como Enviar, Converter e Baixar Livros

### Método A — Pelo Painel Web + Wi-Fi (`http://localhost:8080/admin`)
1. Abra `http://localhost:8080/admin`, clique em **`Senha`** no canto superior direito e informe sua senha fixa.
2. **Se seu livro está em PDF, MOBI ou AZW3:**
   - Abra a aba **`Conversor PDF / MOBI → EPUB`**.
   - Arraste o arquivo, escolha as opções desejadas e clique em **`Converter para EPUB`**.
   - Use **`Pré-visualizar`** para testar capítulos, tamanho de fonte e os temas *Papel Dia* / *Papel Noite* / *OLED*.
   - Clique em **`Baixar EPUB`**.
3. **Para publicar na biblioteca do Switch:**
   - Abra a aba **`Biblioteca & Upload EPUB`**, arraste o arquivo **`.epub`** e clique em **`Enviar EPUB para a biblioteca`**.
4. **No Switch:** abra a aba **`Catálogo Online`** (`R`), selecione o livro para **Baixar** e depois toque novamente (ou aperte **`A`**) para **Ler** offline!

### Método B — 100% Offline via Cabo USB (sem servidor)
- Conecte via **DBI (`Run MTP responder`)** e copie qualquer arquivo **`.epub`** diretamente para:
  ```text
  switch/switch-reader/books/
  ```
- Ao abrir o **Switch Reader**, o livro aparece automaticamente na aba **`Meus Livros`**.

---

## 7. Guia Completo de Controles e Atalhos na Leitura

### Na Tela de Leitura

| Função | Tela de Toque (Touchscreen) | Joy-Con / Controle |
|---|---|---|
| **Próxima página** | Toque no terço direito ou *swipe* para a esquerda | `R`, `ZR`, `D-Pad →` ou `A` |
| **Página anterior** | Toque no terço esquerdo ou *swipe* para a direita | `L`, `ZL` ou `D-Pad ←` |
| **Abrir / fechar menu superior (HUD)** | Toque no centro da tela | `Y` |
| **Modo Papel Dia / Papel Noite** | Menu central → botão **`Papel`** | `Y` → toque em **`Papel`** |
| **Ajuste rápido de brilho** | Deslize o dedo na vertical na **borda esquerda** da tela | Menu central → **`Luz`** |
| **Fonte (`16–44px`), Temas e Colunas** | Menu central → botão **`Aa`** | Com menu aberto: `D-Pad ↑` / `↓` altera a fonte |
| **Girar tela (`0°` / `90°` / `270°`)** | Menu central → **`Aa`** → **`Girar`** | **`R3`** (pressionar o analógico direito) |
| **Grifar trecho (4 cores)** | **Toque longo (~0,4s)** na palavra → arraste ou toque na palavra final → escolha a cor | **`X`** (ativa cursor) → `D-Pad` move → `A` marca início → `D-Pad` expande → `A` salva |
| **Sumário (TOC) e Lista de Grifos** | Menu central → **`Sumário`** ou **`Grifos`** | **`-`** (alterna gaveta de Sumário e Grifos) |
| **Desgrifar trecho** | **`Grifos`** → **`Desgrifar`** ao lado do trecho | **`-`** até abrir **Grifos** → `D-Pad ↑/↓` para selecionar → **`X`** para desgrifar |
| **Barra rápida de páginas (*Scrubber*)** | Menu central → toque na barra inferior | — |
| **Voltar posição (após pular capítulo/grifo)** | — | **`B`** (fecha painéis ou retorna à página anterior ao salto) |
| **Voltar para a Biblioteca** | Menu central → **`< Biblio.`** | **`+`** (ou `B` quando nenhum painel estiver aberto) |

### Na Biblioteca e nas Configurações

| Função | Tela de Toque | Joy-Con / Controle |
|---|---|---|
| **Alternar `Meus Livros` / `Catálogo Online`** | Toque nas abas no topo | `L` / `R` |
| **Ler livro (ou Baixar do servidor)** | Toque no card do livro | `D-Pad` para escolher + **`A`** |
| **Excluir EPUB do SD** *(mantém grifos/progresso)* | **`Excluir`** no livro → confirmar | **`X`** sobre o livro selecionado → **`A`** para confirmar ou **`B`** para cancelar |
| **Sincronizar catálogo** | Botão **`Sincronizar`** | **`-`** |
| **Abrir Configurações** | Botão **`Configurar`** | **`Y`** (use `D-Pad ↑/↓ + A` ou toque) |
| **Fechar o aplicativo** | — | **`+`** na tela da Biblioteca |

---

## 8. Estrutura de Pastas no Cartão SD

```text
sdmc:/switch/switch-reader/
├── switch-reader.nro       # Aplicativo principal (v2.1.0)
├── config.json             # Preferências salvas (URL, senha, Modo Papel, fonte, brilho, rotação)
├── books/                  # Livros .epub baixados ou copiados manualmente via USB
├── cache/
│   └── covers/             # Cache local de capas (gerenciado automaticamente até 50 MB)
└── data/
    ├── library.json        # Catálogo offline, posição exata de leitura e grifos
    └── logs/
        └── app.log         # Log local de diagnóstico
```
