defmodule Stack do
  use GenServer

  def start do
    GenServer.start_link(__MODULE__, [])
  end

  def push(pid, item) do
    GenServer.cast(pid, {:push, item})
  end

  def pop(pid) do
    GenServer.call(pid, :pop)
  end

  def init(list) do
    {:ok, list}
  end

  def handle_cast({:push, item}, list) do
    {:noreply, [item | list]}
  end

  def handle_call(:pop, _from, []) do
    {:reply, :empty, []}
  end

  def handle_call(:pop, _from, [item | rest]) do
    {:reply, {:ok, item}, rest}
  end
end

defmodule Rpn do
  def main(args) do
    {:ok, stack} = Stack.start()

    result =
      Enum.reduce_while(args, :ok, fn token, _acc ->
        case process(token, stack) do
          :ok -> {:cont, :ok}
          {:error, reason} -> {:halt, {:error, reason}}
        end
      end)

    case result do
      :ok ->
        case Stack.pop(stack) do
          {:ok, value} ->
            case Stack.pop(stack) do
              :empty -> IO.puts(value)
              _ -> IO.puts("Error: too many operands")
            end

          :empty ->
            IO.puts("Error: empty expression")
        end

      {:error, reason} ->
        IO.puts("Error: #{reason}")
    end
  end

  defp process(token, stack) do
    case token do
      "+" -> calculate(stack, &Kernel.+/2)
      "-" -> calculate(stack, &Kernel.-/2)
      "*" -> calculate(stack, &Kernel.*/2)
      "/" -> calculate(stack, &Kernel.//2)
      _ -> push_number(token, stack)
    end
  end

  defp calculate(stack, operation) do
    with {:ok, right} <- Stack.pop(stack),
         {:ok, left} <- Stack.pop(stack) do
      Stack.push(stack, operation.(left, right))

      :ok
    else
      :empty -> {:error, "not enough operands"}
    end
  end

  defp push_number(token, stack) do
    case Float.parse(token) do
      {number, ""} ->
        Stack.push(stack, number)

        :ok

      _ ->
        {:error, "invalid token: #{token}"}
    end
  end
end
