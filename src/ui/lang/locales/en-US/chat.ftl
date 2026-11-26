## The conversation (views/chat.c)

chat-plan = Plan
chat-plan-count = { $done } of { $n }
chat-tool = Tool
chat-thinking = Thinking…
chat-thought = Thought
chat-not-allowed = Not allowed
chat-allowed = Allowed
chat-allow-to = Allow the agent to
# the request card's heading: what kind of thing the agent asks to do
chat-ask-read = Read files
chat-ask-edit = Edit files
chat-ask-search = Search
chat-ask-execute = Terminal
chat-ask-fetch = Network
chat-ask-other = Tool
chat-ask-list = List files
chat-waiting-answer = Waiting for your answer
chat-tools-read = read { $n ->
    [one] { $n } file
   *[other] { $n } files
}
chat-tools-edit = edited { $n ->
    [one] { $n } file
   *[other] { $n } files
}
chat-tools-search = searched { $n ->
    [one] once
   *[other] { $n } times
}
chat-tools-execute = ran { $n ->
    [one] { $n } command
   *[other] { $n } commands
}
chat-tools-fetch = fetched { $n ->
    [one] { $n } page
   *[other] { $n } pages
}
chat-tools-other = used { $n ->
    [one] { $n } tool
   *[other] { $n } tools
}
chat-tools-list = listed { $n ->
    [one] { $n } folder
   *[other] { $n } folders
}
chat-tools-sep = { ", " }
# a tool's row: its verb while it runs and once done, then what it works on
chat-tool-read-now = Reading
chat-tool-read-done = Read
chat-tool-edit-now = Editing
chat-tool-edit-done = Edited
chat-tool-search-now = Searching
chat-tool-search-done = Searched
chat-tool-execute-now = Running
chat-tool-execute-failed = Failed
chat-tool-fetch-now = Fetching
chat-tool-fetch-done = Fetched
chat-tool-list-now = Listing
chat-tool-list-done = Listed
chat-background = { $n ->
    [one] { $n } background task
   *[other] { $n } background tasks
}
chat-background-title = Still running
chat-background-agent = { "Sub-agent: " }
chat-tool-agent-now = Delegating
chat-tool-agent-done = Delegated
chat-ask-agent = Sub-agent
chat-agent-steps = { $n ->
    [one] { $n } tool
   *[other] { $n } tools
}
chat-tools-agent = delegated { $n ->
    [one] { $n } task
   *[other] { $n } tasks
}
chat-tool-other-now = Calling
chat-tool-other-done = Called
# the empty thread's line; the project's name is marked in it
chat-idle-ask = What should we build in { $project }?
chat-asks-more = { $n } more waiting
chat-turn = Turn { $n }
chat-turn-changes-tip = What the agent changed in this turn
chat-back = ↺ Back to here
chat-back-tip = Go back to before this message: files and conversation
chat-terminal = Terminal
chat-files-beside = Files beside the conversation
chat-add-project = Add a project
chat-add-project-desc = Pick a folder. Threads run an agent in it.
chat-add-project-action = Add project
chat-start = Start a thread
chat-start-desc = Choose a project to start a new thread with an agent.
chat-starting = Starting the agent…
chat-first-message = Send a message to start the agent in this project.
chat-error = Error
