# Switch Reader — Servidor Remoto + Painel Web

Servidor FastAPI com SQLite (modo WAL) que fornece:
- **API REST v1** para o aplicativo Nintendo Switch OLED (catálogo, download com suporte a `Range`, progresso e sincronização de grifos).
- **Painel Web `/admin`** com duas abas separadas:
  1. **Biblioteca & Upload EPUB:** envio de `.epub`, edição de metadados, busca, remoção e exportação de grifos em Markdown.
  2. **Conversor PDF / MOBI → EPUB:** conversão local de `.pdf`, `.mobi` e `.azw3` para `.epub` com **pré-visualização estilo Switch OLED** e **download**.

## 1. Rodar localmente no Windows

```powershell
cd server
python -m venv .venv
.\.venv\Scripts\pip install -r requirements.txt
.\.venv\Scripts\uvicorn app.main:app --host 0.0.0.0 --port 8080
```

Na primeira execução, se `SWITCH_READER_API_KEY` não estiver definida no ambiente, uma chave aleatória será criada em `server/data/.api_key` e exibida no terminal.

- Painel Web: `http://localhost:8080/admin`
- Healthcheck: `http://localhost:8080/api/v1/health`

## 2. Acessar de fora da rede local (HTTPS grátis, sem abrir portas)

Usando **Cloudflare Tunnel** (`cloudflared`):

```powershell
cloudflared tunnel --url http://localhost:8080
```

Para endereço fixo permanente com domínio próprio, crie um túnel nomeado (`cloudflared tunnel create switch-reader`) apontando para `http://127.0.0.1:8080`.

## 3. Hospedagem gratuita 24/7 na nuvem (Oracle Cloud Always Free)

A melhor opção gratuita para SQLite + armazenamento persistente de livros é uma VM **Oracle Cloud Always Free** (Ampere ARM até 4 OCPUs / 24 GB RAM / 200 GB de bloco persistente) + **Cloudflare Tunnel**:

1. Provisione uma VM Ubuntu 22.04/24.04 ARM no nível Always Free.
2. Instale Docker e Docker Compose.
3. Clone o repositório, copie `.env.example` para `.env` e defina `SWITCH_READER_API_KEY`.
4. Suba com `docker compose up -d --build` dentro de `server/`.
5. Configure o `cloudflared` como serviço apontando para `http://127.0.0.1:8080`.

*(PaaS gratuitos como Render/Koyeb hibernam por inatividade e usam disco efêmero no plano grátis, o que apaga o SQLite e os livros em reinicializações.)*

## 4. Rodar os testes automatizados

```powershell
.\.venv\Scripts\python -m pytest -v
```

## 5. Conversão PDF para EPUB

O conversor usa a camada de texto e a geometria do PDF para reconstituir a ordem de leitura,
os parágrafos e os títulos. Marcadores com destino confirmado ajudam a organizar partes e
capítulos. As referências do sumário impresso servem para identificar títulos e são retiradas
do fluxo de leitura. O EPUB refluível tem um XHTML por seção de leitura e sumários nav e NCX.

- **Detectar capítulos automaticamente.** Ao desmarcar, o resultado usa seções de leitura numeradas.
- **Remover cabeçalhos/rodapés repetitivos.** Ao desmarcar, o texto marginal e a paginação são mantidos.
- **Incluir capa automática.** A opção usa a primeira página como imagem de capa.

A conversão é local. Se o Tesseract estiver no `PATH` do servidor, o conversor tenta ler
capitulares desenhadas como imagens. Leituras de baixa confiança e páginas sem camada de
texto são indicadas nos avisos do job, com a numeração física do PDF. A conversão de PDFs
inteiramente digitalizados requer antes a criação de uma camada de texto com OCR.

Ilustrações extraídas ficam disponíveis no EPUB. A prévia do painel e o app nativo exibem o
texto. Na dúvida sobre um hífen no fim da linha, o conversor preserva o hífen.
