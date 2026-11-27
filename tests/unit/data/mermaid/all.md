# Every kind

```mermaid
flowchart TD
  CC["Claude Code CLI (Anthropic Messages)"] --> CCP["Loopback #1: cc-proxy (anthropicCompatProxyHost)"]
  CCP -->|"直通 + 400自愈"| A_UP["Anthropic / Cindy网关 / 国产Anthropic兼容口"]
  CCP -->|"localHandler: anthropic-responses-bridge"| O_RESP["ChatGPT订阅 / xAI / OpenAI Responses"]
  CCP -->|"localHandler: claude-provider-bridge"| CPB["responses-chat-bridge 或 pi-ai 8种SDK"]
  CPB --> O_CHAT["DeepSeek / Qwen / Gemini / Bedrock / Vertex / 本地Ollama"]

  CX["Codex CLI (OpenAI Responses)"] --> CXP["Loopback #2: codex-proxy (codex-proxy-host)"]
  CXP -->|"直通 + 400自愈"| O_RESP
  CXP -->|"localHandler: responses-anthropic-bridge"| A_UP
  CXP -->|"localHandler: responses-chat-bridge / pi-provider-transport"| O_CHAT

  PI["Pi CLI (pi --mode rpc)"] -->|"BYOM/预设: 原生8种Adapter直连"| O_CHAT
  PI -->|"托管网关 & 订阅转发"| CCP
```

```mermaid
sequenceDiagram
    autonumber
    actor U as User
    participant A as Alice
    participant J as John
    U->>A: Open the app
    A->>+J: Hello John, how are you?
    loop Every minute
        J-->>A: Great!
    end
    alt is sick
        J->>A: Not so good :(
    else is well
        J->>A: Feeling fresh like a daisy
    end
    Note right of J: Rational thoughts<br/>prevail...
    J->>J: Think it over
    J-->>-A: Done
    A-)U: Notify (async)
    Note over A,J: A typical interaction
```

```mermaid
classDiagram
    Animal <|-- Duck
    Animal <|-- Fish
    Animal <|-- Zebra
    Animal : +int age
    Animal : +String gender
    Animal: +isMammal()
    Animal: +mate()
    class Duck{
        +String beakColor
        +swim()
        +quack()
    }
    class Fish{
        -int sizeInFeet
        -canEat()
    }
    class Zebra{
        +bool is_wild
        +run()
    }
    class Shape~T~{
        <<interface>>
        +draw() T
    }
    Zebra ..|> Shape : implements
    Duck "1" *-- "many" Egg : has
    Fish o-- Pond
```

```mermaid
stateDiagram-v2
    [*] --> Still
    Still --> [*]
    Still --> Moving : push
    Moving --> Still : stop
    Moving --> Crash
    Crash --> [*]
    state Moving {
        [*] --> Slow
        Slow --> Fast : speed up
        Fast --> Slow
    }
    state if_state <<choice>>
    Crash --> if_state
    if_state --> Repair : fixable
    if_state --> Scrap : not
    note right of Crash : Call the insurance
```

```mermaid
erDiagram
    CUSTOMER ||--o{ ORDER : places
    ORDER ||--|{ LINE-ITEM : contains
    CUSTOMER }|..|{ DELIVERY-ADDRESS : uses
    CUSTOMER {
        string name
        string custNumber PK
        string sector "the business sector"
    }
    ORDER {
        int orderNumber PK
        string deliveryAddress FK
    }
```

```mermaid
gantt
    title A Gantt Diagram
    dateFormat YYYY-MM-DD
    section Section
    A task           :a1, 2014-01-01, 30d
    Another task     :after a1, 20d
    section Another
    Task in Another  :crit, 2014-01-12, 12d
    another task     :active, 24d
    Done thing       :done, des1, 2014-01-06, 2014-01-08
    Release          :milestone, m1, 2014-02-20, 0d
```

```mermaid
pie showData title Key elements in Product X
    "Calcium" : 42.96
    "Potassium" : 50.05
    "Magnesium" : 10.01
    "Iron" :  5
```

```mermaid
journey
    title My working day
    section Go to work
      Make tea: 5: Me
      Go upstairs: 3: Me
      Do work: 1: Me, Cat
    section Go home
      Go downstairs: 5: Me
      Sit down: 4: Me
```

```mermaid
timeline
    title History of Social Media Platform
    section Early
      2002 : LinkedIn
      2004 : Facebook : Google
    section Later
      2005 : YouTube
      2006 : Twitter
           : Others
```

```mermaid
gitGraph
    commit id: "init"
    commit
    branch develop
    checkout develop
    commit tag: "v0.1"
    commit
    checkout main
    commit type: HIGHLIGHT
    merge develop tag: "v1.0"
    branch feature
    commit
    checkout develop
    commit
    checkout feature
    commit type: REVERSE
    checkout main
    merge feature
```

```mermaid
mindmap
  root((mindmap))
    Origins
      Long history
    Research
    Tools
```
