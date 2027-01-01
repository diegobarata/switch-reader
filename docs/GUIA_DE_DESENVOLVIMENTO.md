# Guia de Desenvolvimento — Switch Reader (Kindle-like para Nintendo Switch OLED)

> **Status:** Especificação técnica e guia mestre de implementação  
> **Público-alvo:** Desenvolvimento automatizado e manutenção do monorepo `switch-reader`  
> **Plataforma principal:** Nintendo Switch OLED (Horizon OS 23.6.0 / Atmosphère 1.12.3) + Servidor Remoto próprio

---

## 1. Visão Geral e Perfil do Hardware/CFW Alvo

O **Switch Reader** é um aplicativo homebrew de leitura digital estilo **Kindle** projetado especificamente para o **Nintendo Switch OLED desbloqueado**. Ele se conecta a um servidor remoto controlado por você (onde você envia e gerencia seus livros), permite baixar títulos para leitura 100% offline, navegar livremente entre páginas e capítulos, ajustar o tamanho da fonte em tempo real, grifar trechos (com persistência e sincronização opcional) e controlar a luminosidade da tela (hardware + dimmer de software).

### 1.1 Dados Reais do Console Alvo

Os parâmetros abaixo foram extraídos diretamente da captura do **CNX Updater** fornecida:

| Parâmetro | Valor Detectado | Impacto Técnico no Projeto |
|---|---|---|
| **Modelo** | **Nintendo Switch OLED** | Tela de 7.0", resolução nativa `1280×720` (~209 PPI), painel OLED com subpixel RGB-stripe/S-Stripe (texto mais nítido que PenTile), sujeito a *black smear* em preto puro sob baixo brilho. |
| **Firmware (HOS)** | **23.6.0** | Pós-quebra de ABI do TLS (introduzida no FW 21.0.0) e com alterações de `sfdnsres` (c-ares) e `fs` (`BatchRead`). Exige toolchain atualizada. |
| **CFW** | **Atmosphère 1.12.3** | Pacote **CNX 23.6.0-1** (CostelaBR v4.2.4). Suporta homebrews modernos compilados com `libnx` atual. |
| **NAND / Proteção** | **emuNAND em arquivos** ("Sistema protegido") | Ambientes protegidos usam `dns.mitm` / Exosphere para bloquear servidores Nintendo. Domínios próprios do usuário continuam acessíveis via HTTPS normal. |
| **Espaço Livre** | **9.05 GB** | Requer política enxuta de armazenamento: livros compactos (`.epub`), cache LRU de capas e remoção local preservando progresso e grifos. |

### 1.2 Implicações Técnicas Obrigatórias (FW 23.6.0 / Atmosphère 1.12.3)

1. **Quebra de ABI do TLS no Kernel (FW 21.0.0+):**  
   A partir do firmware 21.0.0, a Nintendo passou a escrever em áreas antes reservadas do *Thread Local Storage* (TLS) do Horizon OS. Homebrews compilados com `libnx` antigo sofrem corrupção de memória e travamentos aleatórios (inclusive ao fechar o app).  
   - **Regra obrigatória:** compilar sempre com **`libnx >= 4.10.0`** e **`devkitA64`** atualizados (nunca usar imagens Docker ou toolchains antigos).

2. **HTTPS no Horizon OS (`libcurl` + `mbedTLS`):**  
   O Switch não expõe um repositório global de certificados CA como Windows ou Linux. Sem configuração explícita, chamadas HTTPS falham com erro de verificação SSL.  
   - **Regra obrigatória:** inicializar `socketInitializeDefault()` e `romfsInit()`, embarcar `cacert.pem` (bundle Mozilla/cURL) em `romfs/cacert.pem` e configurá-lo via:
     ```cpp
     curl_easy_setopt(curl, CURLOPT_CAINFO, "romfs:/cacert.pem");
     curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
     curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
     ```
   - Nunca desabilitar `CURLOPT_SSL_VERIFYPEER` em produção.

3. **Applet Mode vs. Full Application Mode (Title Takeover / NSP Forwarder):**  
   - Ao abrir pelo **Álbum** (Applet Mode), a memória disponível é severamente limitada (bem menor que os ~3.2 GB de jogos).  
   - Ao abrir com **Title Takeover** (segurando `R` em um jogo) ou via **NSP Forwarder** na tela inicial, o app roda em **Full RAM**.  
   - **Meta de engenharia:** manter o consumo de RAM do leitor **abaixo de 60–80 MB** (atlas de glifos compacto, extração de apenas 1 capítulo por vez, capas 240×360), garantindo estabilidade total até em Applet Mode. O app detecta o modo em execução via `appletGetAppletType()` para exibir aviso discreto apenas se necessário.

4. **Gestão de Armazenamento (9.05 GB livres):**  
   - Um livro `.epub` típico ocupa entre **0.5 MB e 3 MB** (100 livros ≈ 150 MB).  
   - Cache de capas limitado (ex.: máximo 50 MB, política LRU).  
   - Opção **"Remover do Switch"** apaga apenas o `.epub` local; progresso de leitura e grifos permanecem salvos no SQLite local e sincronizados no servidor.

---

## 2. Estudo Comparativo de Formatos: EPUB vs. PDF vs. Outros Meios

Como o objetivo é replicar a experiência de um **Kindle** (texto confortável, ajuste de fonte, grifos duráveis e economia de bateria/contraste no OLED), a escolha do formato define a qualidade de todo o projeto.

### 2.1 Comparativo Técnico

| Critério | **EPUB 2 / 3** | **PDF** | **MOBI / AZW3** | **TXT / Markdown** | **CBZ / CBR** | **JSON pré-processado no servidor** |
|---|---|---|---|---|---|---|
| **Texto refluível** | Sim (nativo) | Não (layout fixo) | Sim (legado) | Sim | Não (imagens) | Sim |
| **Aumentar / diminuir fonte** | Instantâneo e nítido | Ruim (vira zoom/pan horizontal) | Sim | Instantâneo | Não | Instantâneo |
| **Grifos estáveis ao mudar fonte/rotação** | Excelente (DOM/offset semântico) | Médio (coordenadas quebram ao refluir) | Limitado | Bom (offset) | Inviável (sem texto) | Excelente |
| **Temas OLED (`#000000` real)** | Nativo | Ruim (exige inversão de imagem/filtros) | Nativo | Nativo | Ruim | Nativo |
| **Tamanho típico por livro** | 0.5 – 3 MB | 5 – 80 MB | 0.5 – 4 MB | 0.1 – 1 MB | 30 – 300 MB | 0.3 – 2 MB |
| **Sumário (TOC), capítulos e capas** | Completo (`toc.ncx`/`nav.xhtml`, `.opf`) | Parcial (bookmarks nem sempre existem) | Parcial | Não possui | Não possui | Depende do servidor |
| **Complexidade de parsing no Switch** | Baixa-Média (`miniz` + `pugixml`) | Alta (`switch-mupdf`, pesado em RAM) | Alta (formato proprietário) | Muito baixa | Baixa | Muito baixa |
| **Funciona se copiado direto no SD?** | Sim (padrão aberto) | Sim | Sim | Sim | Sim | Não (acoplado ao servidor) |
| **Compatibilidade com bibliotecas/Calibre** | Excelente (padrão universal) | Excelente | Em desuso pela Amazon | Simples | Mangás/HQs | Nenhuma |

### 2.2 Decisão Arquitetural

1. **Formato Principal (MVP e Padrão): `EPUB (.epub)`**  
   É o único formato aberto que entrega uma experiência Kindle real no Switch OLED: texto 100% refluível, mudança de fonte instantânea sem distorção, grifos ancorados em texto que sobrevivem à rotação da tela e à troca de fonte, temas preto puro reais e arquivos minúsculos para seus 9.05 GB livres.

2. **Abordagem Híbrida Inteligente (Servidor + Cliente):**  
   - **No servidor:** ao enviar um `.epub`, o backend extrai automaticamente metadados (título, autor, idioma, sinopse, sumário, SHA-256) e gera uma capa otimizada (`240×360` JPG) para navegação rápida no catálogo. O arquivo `.epub` original é armazenado e servido intacto.
   - **No Switch:** o app baixa apenas o catálogo leve (JSON + capas sob demanda) e, quando o usuário escolhe um livro, baixa o `.epub` para o cartão SD. O parsing e a paginação acontecem localmente no Switch, garantindo leitura 100% offline e compatibilidade até com arquivos `.epub` colocados manualmente na pasta de livros do SD.

3. **Por que NÃO usar JSON pré-processado como formato exclusivo?**  
   Acoplaria os livros à API do servidor (se você quisesse ler um `.epub` copiado via USB/FTP, não funcionaria) e exigiria reprocessar o acervo inteiro toda vez que o motor de layout evoluísse.

4. **PDF e outros formatos (Fase 2 / Opcional):**  
   PDFs de página fixa (A4/Carta) em uma tela 7" `1280×720` ficam com letras minúsculas; dar zoom obriga a arrastar a página o tempo todo. Caso você precise futuramente:
   - **Livros textuais em PDF/MOBI/AZW3:** conversão automática no servidor para `.epub` (via Calibre CLI `ebook-convert` ou pipeline leve).
   - **PDFs técnicos / artigos / mangás (CBZ):** módulo leitor separado com `switch-mupdf` (zoom/recorte de margens) sem poluir o motor principal de EPUB.

---

## 3. Design e Engenharia Específicos para o Switch OLED

O painel do Switch OLED tem características físicas únicas que guiam diretamente o design visual, a tipografia e o controle de energia.

### 3.1 Ergonomia de Tela e Tipografia

- **Dimensões e densidade:** 7.0", `1280×720` pixels (~209 PPI). Por usar arranjo de subpixel **RGB-stripe/S-Stripe** (e não PenTile), fontes renderizadas em escala de cinza com **FreeType + HarfBuzz** ficam bastante limpas mesmo a 209 PPI.
- **Faixa recomendada de fonte:** `16 px` a `44 px` (padrão inicial: `24 px`, passo de `2 px`).
- **Largura ideal de leitura (medida):** ~60–75 caracteres por linha. Em paisagem (`1280×720`) isso é alcançado com margens generosas (1 coluna centralizada) ou modo **2 colunas lado a lado** (estilo livro físico aberto).
- **Famílias de fonte recomendadas (embarcadas em `romfs/fonts/`):**
  - *Serifa para leitura longa:* **Literata** ou **Merriweather** / **Source Serif 4** (Regular, Bold, Italic, BoldItalic).
  - *Sem serifa para UI e opção alternativa:* **Atkinson Hyperlegible** ou **Inter**.
  - *Fallback de símbolos/Unicode:* cobertura completa de acentuação PT-BR (`áàâãéêíóôõúç`, travessões `—`, aspas tipográficas `“”`, reticências `…`).

### 3.2 Paletas / Temas Calibrados para OLED

No OLED, branco puro (`#FFFFFF`) sobre preto puro (`#000000`) causa *halation* (cansaço visual em ambiente escuro), enquanto preto puro em rolagem/transição causa *black smear* (pixels demoram a acender). Por isso, o leitor oferece **4 temas calibrados**:

| Tema | Fundo | Texto Principal | Texto Secundário / HUD | Destaque / Link | Uso Ideal |
|---|---|---|---|---|---|
| **OLED Preto Puro** | `#000000` | `#D4D4D4` | `#707070` | `#6BA4FF` | Leitura estática noturna; pixels totalmente desligados (máxima economia de bateria). |
| **OLED Carvão (Anti-Smear)** | `#121216` | `#DCDCE0` | `#7E7E8A` | `#7AAEFF` | Padrão recomendado; evita *black smear* mantendo excelente contraste. |
| **Noturno Âmbar** | `#000000` | `#E5A95A` | `#8C6736` | `#FFB86C` | Leitura na cama; redução drástica de luz azul. |
| **Sépia / Papel** | `#F4ECD8` | `#2B2620` | `#7A7062` | `#8B4513` | Ambiente iluminado / luz do dia. |

> **Regra de cores de grifo:** cada uma das 4 cores de marcação (*Amarelo*, *Verde*, *Azul*, *Rosa*) tem dois presets de opacidade/luminância — um suave para fundo escuro/OLED (texto continua legível sem ofuscar) e outro pastel clássico para o tema Sépia.

### 3.3 Controle de Luz (Brilho) em Duas Camadas

Para oferecer conforto superior ao do sistema padrão do Switch, o controle de brilho opera em **duas camadas**:

#### Camada 1 — Hardware Nativo (`libnx` serviço `lbl`)
O serviço `lbl` (`nn::lbl::detail::ILblController`) controla diretamente o painel OLED com float normalizado de `0.0f` a `1.0f`.

> **Pitfall crítico (Sensor de Luz Ambiente `BH1730`):** se o **Brilho Automático** do console estiver ativo, o sistema sobrescreve continuamente o valor manual enviado por `lblSetCurrentBrightnessSetting()`. É obrigatório desativá-lo ao assumir controle manual (e restaurar o estado original ao fechar o app!).

```cpp
#include <switch.h>

class SwitchBrightnessController {
    float initialBrightness_ = 0.5f;
    bool  initialAuto_       = false;
    bool  initialized_       = false;

public:
    bool init() {
        if (R_FAILED(lblInitialize())) return false;
        initialized_ = true;

        lblGetCurrentBrightnessSetting(&initialBrightness_);
        lblIsAutoBrightnessControlEnabled(&initialAuto_);
        return true;
    }

    bool setHardwareBrightness(float level01) {
        if (!initialized_) return false;
        if (level01 < 0.0f) level01 = 0.0f;
        if (level01 > 1.0f) level01 = 1.0f;

        // Evita que o sensor BH1730 sobrescreva o brilho manual
        lblDisableAutoBrightnessControl();
        return R_SUCCEEDED(lblSetCurrentBrightnessSetting(level01));
    }

    float getHardwareBrightness() const {
        float value = initialBrightness_;
        if (initialized_) lblGetCurrentBrightnessSetting(&value);
        return value;
    }

    void setAutoBrightness(bool enabled) {
        if (!initialized_) return;
        if (enabled) lblEnableAutoBrightnessControl();
        else         lblDisableAutoBrightnessControl();
    }

    void shutdown() {
        if (!initialized_) return;
        // Restaura estado do usuário antes de encerrar (opcional/configurável)
        lblSetCurrentBrightnessSetting(initialBrightness_);
        setAutoBrightness(initialAuto_);
        lblExit();
        initialized_ = false;
    }
};
```

#### Camada 2 — Dimmer de Software e Filtro Quente
No escuro absoluto, mesmo o brilho mínimo de hardware do Switch OLED pode parecer forte. O renderizador aplica uma camada translúcida final (*overlay*) sobre toda a tela:
- **Dimmer Extra (0% a 65%):** escurece os tons claros usando alpha preto (preservando toque/legibilidade) sem desligar a tela.
- **Filtro Noturno / Luz Quente (0% a 50%):** overlay âmbar (`rgba(255, 140, 40, alpha)`) ajustável no painel rápido.

#### UX de Controle de Luz
- **Gesto rápido:** deslizar verticalmente na borda esquerda da tela (faixa de 10% da largura) altera o brilho em tempo real (hardware de 100%→0%, e continua suavemente para o dimmer extra se habilitado).
- **Controles físicos:** painel rápido no HUD (`Y` ou toque central) com sliders de Brilho, Auto-brilho, Dimmer Extra e Filtro Quente; opção de atalho rápido `ZR + D-Pad ↑/↓` (ou `L`/`R` no menu).

### 3.4 Orientações de Tela (Paisagem e Retrato / Tate)

O usuário poderá alternar entre **3 orientações** instantaneamente:
- **0° Paisagem (`1280×720`):** leitura com 1 coluna centralizada ou **2 colunas** (modo livro aberto).
- **90° Retrato / Tate (`720×1280`):** segurando o Switch OLED na vertical como um Kindle real (sem Joy-Cons ou com um Joy-Con avulso na mão como passador de páginas sem fio!).
- **270° Retrato Invertido (`720×1280`):** permite deixar a porta USB-C / saída de fone no lado mais confortável.

> **Importante:** toda a renderização ocorre em uma *target texture* lógica (`viewW × viewH`), rotacionada na apresentação final via `SDL_RenderCopyEx`. Uma função central `mapScreenToLogical(x, y)` remapeia toques e o D-Pad/analógico muda de eixo automaticamente conforme a rotação.

### 3.5 Proteção contra Burn-in e Economia de Bateria

Embora testes de longa duração mostrem que o painel do Switch OLED é bastante resistente a burn-in, boas práticas garantem zero retenção e ótima autonomia:
- **HUD auto-ocultável:** durante a leitura, a tela exibe apenas o texto (opcionalmente um indicador mínimo de página/bateria em opacidade ~35%, totalmente desligável no modo imersivo).
- **Renderização sob demanda (FPS adaptativo):** enquanto o usuário lê uma página estática, o loop principal espera eventos (`SDL_WaitEventTimeout`) reduzindo uso de CPU/GPU e aquecimento; volta a 60 FPS apenas durante animações, swipes ou seleção de grifos.
- **Monitor de bateria:** `psmInitialize()` + `psmGetBatteryChargePercentage(&pct)` para exibir bateria real no HUD.
- **Controle de suspensão (Auto-Sleep):** `appletSetAutoSleepDisabled(true)` durante leitura ativa combinado com um timer interno configurável (ex.: 5, 10, 15 min sem interação reativa o sleep) para evitar apagar a tela no meio de uma página longa sem gastar bateria se o usuário dormir.

---

## 4. Arquitetura Completa do Sistema (Cliente Switch + Servidor Remoto)

```mermaid
flowchart TD
    Admin["Administrador (Browser PC/Celular)"] -->|"Upload EPUB / Metadados / Grifos"| WebUI["Painel Web Admin (HTML/CSS/JS embutido)"]
    WebUI --> API["Servidor Remoto (Python FastAPI + Uvicorn)"]
    API --> ServerDB["SQLite (Catálogo, Progresso, Grifos)"]
    API --> BookStore["Storage de Arquivos (.epub + capas 240x360)"]

    API <-->|"API REST HTTPS + Bearer Token"| Net["libcurl + mbedTLS (romfs:/cacert.pem)"]
    Net --> SwitchApp["Cliente Switch Reader (C++20 / SDL2)"]

    subgraph Switch["Nintendo Switch OLED (FW 23.6.0 / Atmosphère 1.12.3)"]
        SwitchApp --> EpubEngine["Motor EPUB (miniz + pugixml + XHTML)"]
        EpubEngine --> Layout["Paginador Refluível (FreeType + HarfBuzz)"]
        Layout --> Renderer["Renderizador OLED (Temas + Rotação + Dimmer)"]
        SwitchApp --> LocalDB["SQLite Local (sdmc:/switch/switch-reader/data/)"]
        SwitchApp --> Platform["IPlatform / libnx (lbl, psm, swkbd, applet)"]
    end
```

### 4.1 Arquitetura do Cliente Switch (`client/`)

#### Stack C++20 Selecionada

| Componente | Biblioteca | Origem | Motivo da Escolha |
|---|---|---|---|
| **Build system** | **CMake** | Host + toolchain devkitA64 | Dual-target real: compila o mesmo app como executável **Windows (Simulador)** e como **`.nro` (Switch)**. |
| **Janela, input, GPU 2D** | **SDL2** | `switch-sdl2` | Renderização acelerada, toque multi-finger, rotação 90°/270°, suporte a Joy-Con e baixo overhead. |
| **Fontes e shaping** | **FreeType + HarfBuzz** | `switch-freetype`, `switch-harfbuzz` | Kerning, ligaduras e métricas exatas por glifo essenciais para quebra de linha PT-BR e hit-testing. |
| **Rede HTTPS** | **libcurl (mbedTLS)** | `switch-curl` | Downloads streaming (com `Range`), timeout, retry e TLS validado via `cacert.pem`. |
| **Banco local** | **SQLite3** | `switch-sqlite` | Transações seguras para progresso, grifos, bookmarks e fila de sincronização offline. |
| **Descompactação ZIP** | **miniz** | Vendored (header/C leve) | Lê arquivos internos do `.epub` direto em memória sem extrair centenas de arquivos no SD. |
| **Parser XML** | **pugixml** | Vendored (C++) | Rápido e leve para `container.xml`, `content.opf` e `toc.ncx`/`nav.xhtml`. |
| **Imagens** | **stb_image** | Vendored (header-only) | Decodificação simples de capas e ilustrações JPEG/PNG dentro dos EPUBs. |
| **JSON** | **nlohmann/json** | Vendored (header-only) | Serialização limpa para configuração e payloads da API REST. |

> **Por que SDL2 + motor de texto customizado em vez de Borealis?**  
> O Borealis é ótimo para menus estilo Horizon OS, mas dificulta drasticamente: (1) *hit-testing* preciso por palavra/caractere para grifos em texto paginado; (2) rotação nativa da tela inteira em 90°/270° (modo Kindle vertical); (3) overlay de dimmer/filtro quente e renderização sob demanda; e (4) iteração rápida no Windows com simulação idêntica. Com SDL2 + FreeType + HarfBuzz temos controle total e consumo de RAM muito menor.

#### Abstração `IPlatform` (Portabilidade Total Desktop ↔ Switch)
Toda interação específica do console fica isolada atrás de uma interface:
- `SwitchPlatform` (`libnx`): `lbl` (brilho/auto-brilho), `psm` (bateria), `applet` (auto-sleep/modo applet), `swkbd` (teclado nativo para URL, chave API, busca e notas de grifo), `sdmc:/switch/switch-reader/` e mapeamento Hid/Touch.
- `DesktopPlatform` (Windows/Linux): simula brilho/dimmer, bateria fixa configurável, entrada de texto in-app, `./sandbox_sd/`, mouse emulando touchscreen e teclado emulando Joy-Con.

#### Pipeline do Motor EPUB e Paginação Refluível
1. **Abertura do livro (`EpubDocument`):** `miniz` abre o `.epub` e mantém índice em memória. `pugixml` lê `META-INF/container.xml` → `content.opf` (metadados, `manifest`, `spine`) → `nav.xhtml` ou `toc.ncx` (Sumário).
2. **Parse de capítulo sob demanda:** apenas o capítulo ativo (e opcionalmente o próximo/anterior em background) é extraído e convertido por um **parser tolerante de XHTML** em uma lista plana de blocos estruturados:
   - `BlockType`: `Paragraph`, `Heading(1..6)`, `Blockquote`, `ListItem`, `Image`, `HorizontalRule`.
   - Cada bloco contém `InlineRun` (`text`, `bold`, `italic`, `linkHref`) e cada caractere recebe um **índice UTF-8 determinístico dentro do capítulo** (`char_offset`).
3. **Medição, Shaping e Quebra de Linha (`LayoutEngine`):**
   - Usa HarfBuzz + FreeType com **atlas de glifos LRU** (evita rasterizar o mesmo caractere repetidamente).
   - Quebra palavras respeitando espaços, hífens e pontuação; mede largura real de cada palavra.
   - Agrupa linhas em `PageSlice` (até caber na altura útil da coluna).
   - Cada palavra posicionada gera um `WordBox { Rect rect; uint32_t charStart; uint32_t charEnd; uint32_t blockIdx; }`, usado diretamente para **seleção e pintura de grifos**.
4. **Preservação de Posição (Âncora Semântica):**  
   Ao aumentar/diminuir a fonte, mudar margens, tema ou rotacionar a tela, o leitor salva `(chapterIdx, firstVisibleCharOffset)`, recalcula apenas as páginas do capítulo ativo e posiciona exatamente na página que contém aquele `charOffset`.

#### Sistema de Grifos (Highlights)
- **Identificação estável:** `(uuid, book_id, chapter_idx, start_char, end_char, color_id, quote_text, note, created_at, updated_at, sync_status)`.
  - `quote_text` guarda o trecho selecionado como referência de exibição (e fallback caso o EPUB seja atualizado).
  - Por usar `(chapter_idx, start_char, end_char)`, o grifo acompanha o texto em qualquer tamanho de fonte, coluna ou rotação.
- **Interação Touchscreen (principal):**
  - **Toque longo (~350 ms)** em uma palavra ativa o modo seleção e destaca a palavra com duas alças (*handles*) arrastáveis (início e fim).
  - Ao soltar, surge uma barra flutuante minimalista com: **4 cores**, botão **Nota** (abre teclado virtual `swkbd`), **Copiar/Ver** e **Excluir**.
- **Interação Joy-Con:**
  - Botão `X` entra no modo **Cursor de Seleção**; `D-Pad` move a âncora palavra a palavra; `A` marca início → move → `A` marca fim e abre a barra de cores.
- **Renderização:** antes de desenhar os glifos da página, o renderizador cruza os grifos do capítulo com os `WordBox` visíveis e pinta retângulos arredondados atrás das palavras selecionadas.

#### Navegação Livre (Mapa de Controles)

| Ação | Touchscreen | Joy-Con / Controle (0° Paisagem) |
|---|---|---|
| **Próxima página** | Toque no terço direito ou *swipe* ← | `R`, `ZR`, `D-Pad →`, `A` |
| **Página anterior** | Toque no terço esquerdo ou *swipe* → | `L`, `ZL`, `D-Pad ←` |
| **Abrir/fechar HUD** | Toque no terço central | `Y` ou `D-Pad ↑` |
| **Brilho rápido** | Deslizar verticalmente na borda esquerda | `ZR + D-Pad ↑/↓` |
| **Aumentar / diminuir fonte** | Slider no painel `Aa` (ou pinça opcional) | `D-Pad ↓` / painel `Aa` |
| **Grifar trecho** | Toque longo na palavra + arrastar alças | `X` (ativa cursor) + `D-Pad` + `A` |
| **Sumário / Grifos / Ir para pág.** | Botões no HUD ou barra *scrubber* | `-` (menu rápido) |
| **Voltar (pilha de saltos)** | Botão `Voltar` após pular via TOC/grifo | `B` |
| **Rotacionar tela (0°/90°/270°)** | Botão no painel `Aa` | `R3` (clique analógico direito) |
| **Sair / voltar à biblioteca** | Botão `Biblioteca` no HUD | `+` (salva estado e fecha/volta) |

*(Em modo Retrato 90°/270°, os eixos do D-Pad e as zonas de toque são remapeados automaticamente pela rotação ativa.)*

#### Layout de Arquivos no Cartão SD do Switch
```text
sdmc:/switch/switch-reader/
├── switch-reader.nro
├── config.json              # URL do servidor, API key, tema, fonte, brilho, rotação
├── data/
│   ├── reader.db            # SQLite: livros, progresso, grifos, bookmarks, fila sync
│   └── logs/
│       └── app.log          # Log rotativo para diagnóstico
├── books/
│   └── <book_uuid>.epub     # Livros baixados (e pasta opcional local/)
└── cache/
    └── covers/
        └── <book_uuid>.jpg  # Capas 240x360 (cache LRU máx. 50 MB)
```

---

### 4.2 Arquitetura do Servidor Remoto (`server/`)

#### Stack
- **Python 3.11+**, **FastAPI**, **Uvicorn**, **SQLite** (modo WAL), **Pillow** (redimensionamento de capas para `240×360` JPG), parser EPUB leve (`zipfile` + `xml.etree.ElementTree`).
- **Painel Web Admin** embutido (HTML/CSS/JS responsivo servido pelo próprio FastAPI em `/admin`), organizado em **2 abas separadas**:
  1. **Aba 1 — Biblioteca & Upload de EPUB:**
     - Upload *drag-and-drop* exclusivo para arquivos `.epub`.
     - Edição de título, autor, tags, sinopse e substituição de capa.
     - Visualização e busca de livros, estatísticas de progresso e leitura.
     - Visualização de todos os **grifos e notas** sincronizados do Switch + botão **Exportar em Markdown (`.md`)**.
     - Configuração da `API_KEY` para conectar o app no Switch.
  2. **Aba 2 — Conversor PDF / MOBI → EPUB:**
     - Upload *drag-and-drop* de arquivos `.pdf`, `.mobi` e `.azw3` com opções de conversão (título/autor opcionais, detecção de capítulos, remoção de cabeçalhos/rodapés repetitivos e inclusão de capa).
     - **Pré-visualização interativa estilo Switch OLED** (sumário de capítulos, ajuste de fonte `A-`/`A+` e os 4 temas OLED).
     - **Download direto do `.epub` convertido** (arquivos temporários com limpeza automática após TTL de 24h).

#### Contrato da API REST v1

Autenticação em todos os endpoints (exceto `/health`): header `Authorization: Bearer <API_KEY>` (ou `?token=<API_KEY>` apenas para mídia/downloads acessados diretamente por `<img>`/`<a>` no navegador).

| Método | Rota | Descrição |
|---|---|---|
| `GET` | `/api/v1/health` | Status do servidor, versão da API e timestamp. |
| `GET` | `/api/v1/books` | Lista catálogo paginado (`?q=`, `?tag=`, `?updated_after=`). Retorna metadados, `sha256`, `file_size`, `has_cover`. |
| `GET` | `/api/v1/books/{id}` | Detalhes completos de um livro (sinopse, capítulos, progresso atual). |
| `GET` | `/api/v1/books/{id}/cover` | Capa otimizada `240×360` JPG (com `ETag`/`Cache-Control`). |
| `GET` | `/api/v1/books/{id}/download` | Download streaming do `.epub` com suporte a `Range` (retomada de download) e header `X-SHA256`. |
| `GET` | `/api/v1/books/{id}/progress` | Progresso salvo no servidor. |
| `PUT` | `/api/v1/books/{id}/progress` | Atualiza progresso (*last-write-wins* por `updated_at` UTC). |
| `GET` | `/api/v1/books/{id}/highlights` | Lista grifos/notas do livro (`?since=<iso>`). |
| `POST` | `/api/v1/books/{id}/highlights/sync` | Sincronização em lote idempotente (criação, edição e soft-delete via `uuid` + `updated_at`). |
| `POST` | `/api/v1/admin/books` | Upload `multipart/form-data` exclusivo de `.epub`, extração automática de metadados e capa. |
| `PATCH` | `/api/v1/admin/books/{id}` | Atualiza metadados/tags/capa. |
| `DELETE` | `/api/v1/admin/books/{id}` | Remove livro do servidor (mantendo opção de exportar grifos). |
| `GET` | `/api/v1/admin/books/{id}/highlights/export` | Exporta grifos e notas do livro em Markdown. |
| `POST` | `/api/v1/admin/converter/convert` | Converte `.pdf`/`.mobi`/`.azw3` para `.epub` (temporário, TTL 24h). |
| `GET` | `/api/v1/admin/converter/jobs` | Lista conversões recentes ainda válidas. |
| `GET` | `/api/v1/admin/converter/{job_id}/preview` | Retorna sumário e HTML sanitizado do capítulo para pré-visualização. |
| `GET` | `/api/v1/admin/converter/{job_id}/cover` | Capa `240×360` JPG gerada na conversão. |
| `GET` | `/api/v1/admin/converter/{job_id}/download` | Download do `.epub` convertido. |
| `DELETE` | `/api/v1/admin/converter/{job_id}` | Descarta uma conversão antes do TTL. |

#### Esquema SQLite — Servidor (`server.db`)
```sql
PRAGMA journal_mode = WAL;

CREATE TABLE IF NOT EXISTS books (
    id              TEXT PRIMARY KEY,          -- UUID v4
    title           TEXT NOT NULL,
    author          TEXT NOT NULL DEFAULT 'Desconhecido',
    language        TEXT DEFAULT 'pt-BR',
    description     TEXT DEFAULT '',
    tags            TEXT DEFAULT '',           -- CSV ou JSON simples
    file_path       TEXT NOT NULL,
    file_size       INTEGER NOT NULL,
    sha256          TEXT NOT NULL UNIQUE,
    cover_path      TEXT,
    chapter_count   INTEGER DEFAULT 0,
    created_at      TEXT NOT NULL,             -- ISO-8601 UTC
    updated_at      TEXT NOT NULL
);

CREATE TABLE IF NOT EXISTS reading_progress (
    book_id         TEXT PRIMARY KEY REFERENCES books(id) ON DELETE CASCADE,
    chapter_idx     INTEGER NOT NULL DEFAULT 0,
    char_offset     INTEGER NOT NULL DEFAULT 0,
    percent         REAL NOT NULL DEFAULT 0.0,
    updated_at      TEXT NOT NULL
);

CREATE TABLE IF NOT EXISTS highlights (
    uuid            TEXT PRIMARY KEY,
    book_id         TEXT NOT NULL REFERENCES books(id) ON DELETE CASCADE,
    chapter_idx     INTEGER NOT NULL,
    start_char      INTEGER NOT NULL,
    end_char        INTEGER NOT NULL,
    color_id        INTEGER NOT NULL DEFAULT 0, -- 0=Amarelo, 1=Verde, 2=Azul, 3=Rosa
    quote_text      TEXT NOT NULL,
    note            TEXT DEFAULT '',
    deleted         INTEGER NOT NULL DEFAULT 0, -- Soft-delete para sync offline
    created_at      TEXT NOT NULL,
    updated_at      TEXT NOT NULL
);

CREATE INDEX IF NOT EXISTS idx_highlights_book ON highlights(book_id, chapter_idx);
CREATE INDEX IF NOT EXISTS idx_highlights_updated ON highlights(updated_at);

CREATE TABLE IF NOT EXISTS conversion_jobs (
    id              TEXT PRIMARY KEY,
    original_name   TEXT NOT NULL,
    source_format   TEXT NOT NULL,             -- pdf, mobi, azw3
    title           TEXT NOT NULL,
    author          TEXT NOT NULL DEFAULT 'Desconhecido',
    epub_path       TEXT NOT NULL,
    cover_path      TEXT,
    file_size       INTEGER NOT NULL,
    chapter_count   INTEGER NOT NULL DEFAULT 0,
    warnings_json   TEXT NOT NULL DEFAULT '[]',
    created_at      TEXT NOT NULL,
    expires_at      TEXT NOT NULL
);
```

#### Esquema SQLite — Cliente Switch (`reader.db`)
Espelha o esquema acima adicionando colunas locais de controle de download e sincronização:
- `local_books`: `book_id`, `local_path`, `sha256`, `is_downloaded`, `is_local_only`, `last_opened_at`, `chapter_idx`, `char_offset`, `percent`, `dirty_progress`.
- `highlights`: mesmas colunas do servidor + `sync_status` (`0 = synced`, `1 = pending_push`).
- `bookmarks`: `uuid`, `book_id`, `chapter_idx`, `char_offset`, `label`, `created_at`.

#### Opções de Hospedagem e Acesso Remoto
1. **Fase Atual — Local (R\$ 0,00):** rodar `uvicorn` no próprio PC na rede Wi-Fi doméstica (`http://192.168.x.x:8080`). Quando quiser acessar de fora de casa sem abrir portas no roteador, basta ativar **Cloudflare Tunnel (`cloudflared`)** para expor o servidor com HTTPS gratuito (compatível direto com `libcurl` + `cacert.pem`).
2. **Melhor Hospedagem Gratuita 24/7 na Nuvem — Oracle Cloud Always Free + Cloudflare Tunnel:** VM ARM Ampere (até 4 OCPUs, 24 GB RAM) com **200 GB de armazenamento em bloco persistente**, rodando o `Dockerfile`/`docker-compose.yml` 24/7 sem hibernar. *(PaaS gratuitos como Render ou Koyeb não são recomendados aqui porque hibernam por inatividade e usam disco efêmero no plano grátis, apagando o SQLite e os `.epub` a cada reinício.)*

---

## 5. Ambiente de Desenvolvimento, Compilação e Deploy

### 5.1 Diagnóstico Atual da Máquina Windows
Verificação realizada neste workspace:
- **Disponíveis:** `git`, `python 3.14`, `node`.
- **Ainda não instalados:** `devkitPro` (`C:\devkitPro` ausente), `make`, `pacman`, `docker`, e nenhuma distribuição WSL configurada.

### 5.2 Estratégia de Duas Trilhas (Desenvolvimento Ágil + Build Real `.nro`)

1. **Trilha A — Simulador Desktop (Windows):**  
   Compila o código C++20 em poucos segundos no PC com janela `1280×720` (ou `720×1280` girada), mouse simulando touchscreen, teclado simulando Joy-Con e comunicação direta com o servidor FastAPI local. Permite desenvolver e validar 95% da UX, paginação, grifos, temas OLED e sincronização antes mesmo de transferir para o console.

2. **Trilha B — Compilação do Binário Switch (`.nro`) [Decisão Fechada: GitHub Actions]:**  
   - **Método oficial adotado:** workflow **GitHub Actions** (`.github/workflows/build-switch.yml`) usando a imagem oficial `devkitpro/devkita64:latest` (que já traz `devkitA64`, `libnx` atualizado para FW 23.6.0 e `dkp-pacman`). A cada push em `client/**`, gera `switch-reader.nro` pronto para download nos Artifacts — zero instalação pesada no PC Windows.
   - **Alternativa local (opcional):** instalar o **devkitPro Windows Installer (MSYS2)** em `C:\devkitPro` e rodar:
     ```bash
     dkp-pacman -Syu
     dkp-pacman -S switch-dev devkitA64 libnx switch-sdl2 switch-freetype switch-harfbuzz switch-curl switch-sqlite
     ```

### 5.3 Fluxo de Deploy no Nintendo Switch OLED
- **Via Wi-Fi (`nxlink`):** abrir o Homebrew Menu no Switch → apertar `Y` (NetLoader) → no PC rodar `nxlink -a <IP_DO_SWITCH> switch-reader.nro`.
- **Via USB (DBI MTP) ou FTP (`ftpd`):** copiar `switch-reader.nro` para `sdmc:/switch/switch-reader/`.
- **Atalho na Tela Inicial (Opcional):** gerar um **NSP Forwarder** apontando para `sdmc:/switch/switch-reader/switch-reader.nro` para abrir o leitor como um app nativo em **Full RAM** (sem precisar entrar no Álbum/hbmenu).

---

## 6. Estrutura de Diretórios do Repositório

```text
switch-reader/
├── docs/
│   └── GUIA_DE_DESENVOLVIMENTO.md   # Este documento
├── .github/
│   └── workflows/
│       └── build-switch.yml          # CI: compila switch-reader.nro (devkitA64)
├── server/
│   ├── Dockerfile
│   ├── docker-compose.yml
│   ├── requirements.txt
│   ├── .env.example
│   ├── app/
│   │   ├── main.py                   # App FastAPI + rotas
│   │   ├── config.py                 # Env vars (API_KEY, DATA_DIR, etc.)
│   │   ├── db.py                     # SQLite WAL + migrations
│   │   ├── auth.py                   # Bearer token + auth do /admin
│   │   ├── epub_meta.py              # Extração de metadados + capa 240x360 + preview
│   │   ├── converter.py              # Conversor PDF/MOBI/AZW3 -> EPUB
│   │   ├── export_md.py              # Exportação de grifos em Markdown
│   │   └── static/                   # Painel Web Admin de 2 abas (HTML/CSS/JS)
│   └── tests/
│       └── test_api.py
└── client/
    ├── CMakeLists.txt                # Dual-target: Desktop + Switch (.nro)
    ├── cmake/
    │   └── switch.toolchain.cmake
    ├── romfs/
    │   ├── cacert.pem                # Bundle CA para HTTPS (mbedTLS)
    │   └── fonts/                    # Literata, Atkinson Hyperlegible, etc.
    ├── third_party/                  # miniz, pugixml, stb_image, nlohmann/json
    └── src/
        ├── main.cpp
        ├── app/                      # Loop principal, cenas, config.json
        ├── platform/
        │   ├── IPlatform.hpp
        │   ├── SwitchPlatform.cpp    # libnx: lbl, psm, applet, swkbd, hid
        │   └── DesktopPlatform.cpp   # Simulador Windows
        ├── core/
        │   ├── Database.cpp          # SQLite local
        │   ├── ApiClient.cpp         # libcurl + worker thread assíncrona
        │   └── SyncManager.cpp       # Fila offline + sync idempotente
        ├── epub/
        │   ├── EpubDocument.cpp      # ZIP (miniz) + OPF/TOC (pugixml)
        │   ├── XhtmlParser.cpp       # XHTML -> Blocks + InlineRuns + char_offset
        │   └── LayoutEngine.cpp      # FreeType + HarfBuzz + PageSlice + WordBox
        ├── render/
        │   ├── GlyphAtlas.cpp
        │   ├── Theme.hpp             # 4 temas OLED + cores de grifo
        │   └── Renderer.cpp          # SDL2, rotação 0/90/270, dimmer/filtro quente
        └── ui/
            ├── LibraryView.cpp       # Grade de capas, filtro Baixados/Todos, busca
            ├── ReaderView.cpp        # Leitura, touch zones, swipe, alças de grifo
            ├── HudOverlay.cpp        # Menu Aa, brilho, scrubber, TOC, lista grifos
            └── SettingsView.cpp      # Servidor, API Key, sleep timer, cache
```

---

## 7. Roadmap de Desenvolvimento em Fases

| Fase | Objetivo | Principais Entregáveis | Critério de Verificação |
|---|---|---|---|
| **Fase 0 — Fundação** | Estruturar monorepo, CI e ambiente | Estrutura `server/` + `client/`, `CMakeLists.txt`, workflow GitHub Actions, `cacert.pem` e fontes em `romfs/` | Build mínimo Windows + validação do workflow `.nro` |
| **Fase 1 — Servidor Remoto + Admin + Conversor** | Subir backend completo com upload, conversor e API | FastAPI + SQLite WAL + `epub_meta.py` + `converter.py` (PDF/MOBI→EPUB) + endpoints REST v1 + Painel Web `/admin` com 2 abas (Biblioteca EPUB + Conversor com pré-visualização OLED e download) + `Dockerfile` | `pytest` verde; upload de `.epub` extrai capa/metadados e baixa com `Range`; conversão PDF→EPUB gera pré-visualização e `.epub` válido |
| **Fase 2 — Core EPUB & Paginação (Desktop)** | Motor de leitura fiel e rápido | `EpubDocument`, `XhtmlParser`, `LayoutEngine` (FreeType + HarfBuzz), `GlyphAtlas`, âncora semântica | Abrir 3 `.epub` reais PT-BR; mudar fonte/margem mantém exata linha/trecho |
| **Fase 3 — UX OLED, Temas & Brilho** | Experiência Kindle otimizada para OLED | 4 temas OLED, rotação 0°/90°/270°, modo 1 ou 2 colunas, `SwitchPlatform` (`lbl`, `psm`, `applet`), dimmer + filtro quente, gesto de borda esquerda | Testar rotação + touch remapeado + slider hardware/dimmer sem *auto-brightness override* |
| **Fase 4 — Grifos & Navegação Livre** | Interação completa de estudo/leitura | Seleção por toque longo (alças) e Joy-Con (`X` + D-Pad), 4 cores, notas via `swkbd`, TOC, scrubber, "Ir para pág.", histórico `B` | Grifos permanecem exatos após mudar fonte e rotacionar; notas persistem no SQLite |
| **Fase 5 — Rede, Downloads & Sync** | Integração total cliente ↔ servidor | `ApiClient` assíncrono (sem travar UI), cache LRU de capas, download com barra de progresso e resume, sync offline de progresso/grifos + exportação Markdown | Desligar servidor → ler/grifar offline → religar servidor → sync converge sem duplicatas |
| **Fase 6 — Build `.nro` & Validação no OLED** | Empacotar e testar no hardware real | Compilação com `libnx >= 4.10.0`, ícone 256×256, `nacp` (nome/versão/autor), teste em Applet Mode e Full RAM, medição de RAM/bateria | Checklist completo da Seção 9 validado no Switch OLED (FW 23.6.0) |

*(Fase futura opcional — pós-MVP: suporte a conversão automática PDF/MOBI→EPUB no servidor, estatísticas de leitura e leitor separado para PDF/CBZ via `switch-mupdf`.)*

---

## 8. Riscos Técnicos, Armadilhas (Pitfalls) e Mitigações

| Risco / Armadilha | Causa | Mitigação Planejada |
|---|---|---|
| **Crash aleatório ou ao sair no FW 23.6.0** | Quebra de ABI do TLS introduzida no FW 21.0.0 | Compilar exclusivamente com `libnx >= 4.10.0` e `devkitA64` atualizados (via CI ou MSYS2 atualizado). |
| **Erro SSL em toda requisição HTTPS** | Switch não tem CA store nativo | Embutir `romfs:/cacert.pem` e configurar `CURLOPT_CAINFO`. Validar com teste real antes da Fase 6. |
| **Brilho volta sozinho ao valor antigo** | Sensor de luz ambiente (`BH1730`) ativo | Chamar `lblDisableAutoBrightnessControl()` antes de `lblSetCurrentBrightnessSetting()` e restaurar no `shutdown()`. |
| **EPUBs malformados ou URL-encoded** | Arquivos comerciais/amadores com `href="cap%201.xhtml"` ou tags HTML5 abertas | Decodificar `%XX` em caminhos do OPF, normalizar barras e usar parser tolerante de XHTML com recuperação de erro. |
| **Desalinhamento de grifos com acentos PT-BR** | Mistura de byte offset UTF-8 vs. codepoint Unicode | Padronizar **codepoint offset** ou **UTF-8 byte offset determinístico** em toda a pipeline e cobrir com testes unitários com strings acentuadas (`ã`, `é`, `ç`, `—`). |
| ***Black smear* ao folhear no OLED** | Pixels `#000000` demoram a acender em brilho baixo | Disponibilizar o tema **OLED Carvão (`#121216`)** como padrão e desativar animações de scroll contínuo em modo preto puro. |
| **UI congelada durante download/sync** | `curl_easy_perform()` na thread de renderização | Executar rede em worker thread dedicada com fila *thread-safe* e cancelamento limpo ao fechar o app. |
| **Falta de RAM em Applet Mode** | App aberto via Álbum em vez de Title Takeover | Liberar capítulos antigos da memória, manter atlas de glifos com limite fixo, capas `240×360` (alvo < 60–80 MB). |
| **Enchimento dos 9.05 GB livres** | Acúmulo de livros grandes ou cache de capas | Cache LRU de capas (teto de 50 MB), exibir espaço livre do SD nas configurações e permitir apagar livro local mantendo progresso e grifos. |

---

## 9. Critérios de Aceitação (DoD) e Decisões Fechadas

### 9.1 Definition of Done (MVP Completo)
- [ ] Conecta ao servidor remoto via HTTPS (com autenticação Bearer) e lista os livros postados pelo usuário.
- [ ] Permite enviar novos `.epub` pelo painel web `/admin` (Aba 1) com extração automática de metadados e capa.
- [ ] Oferece conversor **PDF / MOBI / AZW3 → EPUB** em aba separada (Aba 2) com **pré-visualização estilo OLED** e **download do `.epub`**.
- [ ] Baixa livros escolhidos para o SD com progresso visível, verificação SHA-256 e leitura 100% offline.
- [ ] Renderiza EPUB com fonte ajustável (16–44 px) mantendo a mesma posição exata de leitura ao redimensionar.
- [ ] Permite grifar trechos (4 cores + nota opcional) via toque ou Joy-Con, persistindo localmente e sincronizando com o servidor.
- [ ] Navegação livre: páginas, capítulos (TOC), barra *scrubber*, "Ir para página N", lista de grifos e retorno (`B`).
- [ ] Controle de luz funcionando com hardware nativo (`lbl`) + dimmer de software/filtro quente + gesto de borda esquerda.
- [ ] Otimizado para Switch OLED: temas Preto Puro, Carvão Anti-Smear, Noturno Âmbar e Sépia; rotação 0°/90°/270°; modo imersivo e economia de bateria.
- [ ] Compila limpo com `libnx >= 4.10.0`, roda estável no FW 23.6.0 / Atmosphère 1.12.3 (tanto em Applet Mode quanto em Full RAM).

### 9.2 Decisões Fechadas
1. **Hospedagem do servidor:** Local no PC por enquanto (`R$ 0,00`, com opção de **Cloudflare Tunnel** para acesso externo HTTPS). Para nuvem gratuita 24/7 com SQLite e disco persistente, o alvo recomendado é **Oracle Cloud Always Free** (VM ARM + 200 GB de disco + Docker + Cloudflare Tunnel).
2. **Pipeline de compilação do `.nro`:** **GitHub Actions** (`.github/workflows/build-switch.yml`) com `devkitpro/devkita64:latest` garantindo `libnx >= 4.10.0` para o FW 23.6.0, mantendo suporte a build local Desktop no `CMakeLists.txt`.
3. **Formatos e Conversor no Painel Web:** **2 abas separadas** — Aba 1 exclusiva para Biblioteca e Upload de `.epub`; Aba 2 dedicada ao **Conversor PDF / MOBI / AZW3 → EPUB** com pré-visualização estilo Switch OLED e download.
